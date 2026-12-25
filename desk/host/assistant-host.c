/* Assistant service. One pathname socket per user. The model is called
 * only when an upstream base is configured. Empty upstream is the
 * assistant_upstream error, not a made-up reply.
 */
#include "frame.h"
#include "json.h"
#include "pg.h"
#include "websearch.h"

#include <curl/curl.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop;
static int g_listen = -1;
static pid_t g_tools[8];
static int g_ntools;

static const char *k_err =
	"{\"error\":{\"message\":\"no upstream configured\",\"type\":\"assistant_upstream\"}}";
static const char *k_system_default =
	"You are Assistant, a desk character on Kanso. Answer in one or two short sentences.";
/* A tool call has to carry the file. The sentence after the tool
 * stays short. 32k is the write budget; a full prompt shrinks it so
 * prompt + completion still fits the window. */
static const int k_desk_tool_tokens = 32768;
static const int k_desk_reply_tokens = 800;
static const int k_desk_file_bytes = 128 * 1024;

struct cfg {
	char upstream[512];
	char model[128];
	char system[512];
	char key[256];
	char profile[32];
};

static void
on_sig(int sig)
{
	(void)sig;
	g_stop = 1;
	if (g_listen >= 0)
		close(g_listen);
}

static void
trim(char *s)
{
	char *e;
	while (*s == ' ' || *s == '\t')
		memmove(s, s + 1, strlen(s));
	e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n'))
		*--e = '\0';
}

static void
apply_line(struct cfg *c, char *line)
{
	char *val;
	trim(line);
	if (line[0] == '\0' || line[0] == '#')
		return;
	val = line;
	while (*val && *val != ' ' && *val != '\t')
		val++;
	if (*val) {
		*val++ = '\0';
		trim(val);
	}
	if (strcmp(line, "upstream") == 0)
		snprintf(c->upstream, sizeof c->upstream, "%s", val);
	else if (strcmp(line, "model") == 0)
		snprintf(c->model, sizeof c->model, "%s", val);
	else if (strcmp(line, "system") == 0)
		snprintf(c->system, sizeof c->system, "%s", val);
	else if (strcmp(line, "api_key_file") == 0) {
		FILE *f;
		char buf[256];
		if (!mode_is(val, 0600))
			return;
		f = fopen(val, "r");
		if (f == NULL)
			return;
		if (fgets(buf, sizeof buf, f) != NULL) {
			trim(buf);
			snprintf(c->key, sizeof c->key, "%s", buf);
		}
		fclose(f);
		memset(buf, 0, sizeof buf);
	}
}

static void
load_file(struct cfg *c, const char *path)
{
	FILE *f;
	char line[1024];
	if (path == NULL || path[0] == '\0')
		return;
	f = fopen(path, "r");
	if (f == NULL)
		return;
	while (fgets(line, sizeof line, f) != NULL)
		apply_line(c, line);
	fclose(f);
}

static void
read_setting(const char *settings, const char *name, char *dst, size_t n)
{
	char path[512];
	FILE *f;
	snprintf(path, sizeof path, "%s/%s", settings, name);
	if (!mode_is(path, 0600))
		return;
	f = fopen(path, "r");
	if (f == NULL)
		return;
	if (fgets(dst, n, f) != NULL)
		trim(dst);
	fclose(f);
}

static void
strip_slash(char *s)
{
	size_t n = strlen(s);
	while (n > 0 && s[n - 1] == '/')
		s[--n] = '\0';
}

static int
upstream_ok(const char *s)
{
	if (s[0] == '\0')
		return 0;
	if (strncmp(s, "http://", 7) != 0 && strncmp(s, "https://", 8) != 0)
		return 0;
	if (strstr(s, "/api/chat") != NULL)
		return 0;
	return 1;
}

static void
load_config(struct cfg *c, const char *settings, const char *home)
{
	char path[512];
	struct pg_env env;
	pg_conn *db;
	char *row;
	char *profile;
	char *model;
	char *upstream;
	memset(c, 0, sizeof *c);
	snprintf(c->profile, sizeof c->profile, "Desktop");
	snprintf(c->system, sizeof c->system, "%s", k_system_default);
	load_file(c, "/usr/share/kanso/assistant/server.conf");
	snprintf(path, sizeof path, "%s/server.conf", settings);
	load_file(c, path);
	load_file(c, "/boot/home/config/settings/Assistant/server.conf");
	strip_slash(c->upstream);
	if (pg_load_env(settings, &env) == 0) {
		db = pg_connect(&env);
		pg_env_clear(&env);
		if (db != NULL && pg_ensure_table(db) == 0) {
			row = pg_pickup(db, "assistant:config", home);
			if (row != NULL) {
				profile = json_string_field(row, "profile");
				model = json_string_field(row, "model");
				upstream = json_string_field(row, "upstream");
				if (profile != NULL && profile[0] != '\0')
					snprintf(c->profile, sizeof c->profile, "%s", profile);
				if (model != NULL && model[0] != '\0')
					snprintf(c->model, sizeof c->model, "%s", model);
				if (upstream != NULL)
					snprintf(c->upstream, sizeof c->upstream, "%s", upstream);
				free(profile);
				free(model);
				free(upstream);
				free(row);
			}
			PQfinish(db);
		} else if (db != NULL) {
			PQfinish(db);
		}
	}
	read_setting(settings, "profile.txt", c->profile, sizeof c->profile);
	read_setting(settings, "model.txt", c->model, sizeof c->model);
	read_setting(settings, "upstream.txt", c->upstream, sizeof c->upstream);
	strip_slash(c->upstream);
	if (c->profile[0] == '\0')
		snprintf(c->profile, sizeof c->profile, "Desktop");
	if (c->system[0] == '\0')
		snprintf(c->system, sizeof c->system, "%s", k_system_default);
}

static void
park_config(const char *settings, const char *home, const struct cfg *c)
{
	struct pg_env env;
	pg_conn *db;
	char *ep;
	char *em;
	char *eu;
	char body[1024];
	if (pg_load_env(settings, &env) != 0)
		return;
	db = pg_connect(&env);
	pg_env_clear(&env);
	if (db == NULL)
		return;
	if (pg_ensure_table(db) != 0) {
		PQfinish(db);
		return;
	}
	ep = json_escape(c->profile);
	em = json_escape(c->model);
	eu = json_escape(c->upstream);
	if (ep && em && eu) {
		snprintf(body, sizeof body,
			"{\"profile\":\"%s\",\"model\":\"%s\",\"upstream\":\"%s\"}",
			ep, em, eu);
		pg_park(db, "assistant:config", "config", home, body);
	}
	free(ep);
	free(em);
	free(eu);
	memset(body, 0, sizeof body);
	PQfinish(db);
}

static void
write_text(const char *dir, const char *name, const char *text)
{
	char path[512];
	char tmp[512];
	int fd;
	if (text == NULL)
		text = "";
	snprintf(tmp, sizeof tmp, "%s/%s.tmp", dir, name);
	snprintf(path, sizeof path, "%s/%s", dir, name);
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
	if (fd < 0)
		return;
	if (write_full(fd, text, strlen(text)) != 0) {
		close(fd);
		unlink(tmp);
		return;
	}
	if (text[0] != '\0' && text[strlen(text) - 1] != '\n')
		write_full(fd, "\n", 1);
	close(fd);
	rename(tmp, path);
	chmod(path, 0600);
}

static void
write_pose(const char *dir, const char *pose, const char *tool)
{
	write_text(dir, "pose.txt", pose);
	write_text(dir, "event.txt", pose);
	write_text(dir, "tool.txt", tool != NULL ? tool : "");
}

/* Spoken reply length. 150 words a minute is 400 ms a word, inside the
 * 120–200 band people read aloud at. The face owns that rate. This only
 * counts words and hands the face a new serial so a repeat count still starts.
 */
static unsigned say_serial;

static int
word_count(const char *s)
{
	int n = 0;
	int in = 0;
	if (s == NULL)
		return 0;
	for (; *s != '\0'; s++) {
		if (*s == ' ' || *s == '\n' || *s == '\t' || *s == '\r')
			in = 0;
		else if (!in) {
			n++;
			in = 1;
		}
	}
	return n;
}

static void
write_say(int words)
{
	char buf[64];
	if (words < 1)
		words = 1;
	say_serial++;
	if (say_serial == 0)
		say_serial = 1;
	snprintf(buf, sizeof buf, "%d %u", words, say_serial);
	write_text("/dev/shm/assistant_face", "say.txt", buf);
	write_text("/dev/shm/assistant_face", "pose.txt", "speaking");
}

static int
profile_has(const char *csv, const char *name)
{
	char pat[80];
	snprintf(pat, sizeof pat, ",%s,", name);
	return strstr(csv, pat) != NULL;
}

static void
load_tool_schemas(const char *manifest, const char *profile, const char *settings,
	char *out, size_t out_n, char *blurb, size_t blurb_n)
{
	FILE *f;
	char line[512];
	char name[64];
	char desc[240];
	char profs[256];
	char custom[1024];
	int in_profiles = 0;
	int first = 1;
	size_t len = 0;
	size_t bl = 0;
	name[0] = desc[0] = profs[0] = custom[0] = '\0';
	snprintf(out, out_n, "[");
	len = 1;
	if (blurb_n > 0)
		blurb[0] = '\0';
	if (strcmp(profile, "Custom") == 0) {
		char path[512];
		FILE *cf;
		snprintf(path, sizeof path, "%s/custom.json", settings);
		if (mode_is(path, 0600)) {
			cf = fopen(path, "r");
			if (cf != NULL) {
				size_t n = fread(custom, 1, sizeof custom - 1, cf);
				custom[n] = '\0';
				fclose(cf);
			}
		}
	}
	f = fopen(manifest, "r");
	if (f == NULL) {
		snprintf(out, out_n, "[]");
		return;
	}
	while (fgets(line, sizeof line, f) != NULL) {
		char *q1;
		char *q2;
		if (strstr(line, "\"profiles\"") != NULL) {
			in_profiles = 1;
			continue;
		}
		if (in_profiles) {
			if (strchr(line, ']') != NULL) {
				in_profiles = 0;
				continue;
			}
			q1 = strchr(line, '"');
			if (q1 != NULL) {
				q2 = strchr(q1 + 1, '"');
				if (q2 != NULL && (size_t)(q2 - q1) < 40) {
					char one[40];
					size_t n = (size_t)(q2 - (q1 + 1));
					memcpy(one, q1 + 1, n);
					one[n] = '\0';
					if (strlen(profs) + n + 2 < sizeof profs) {
						strcat(profs, one);
						strcat(profs, ",");
					}
				}
			}
			continue;
		}
		if (strstr(line, "\"name\"") != NULL) {
			q1 = strchr(line, ':');
			if (q1 != NULL) {
				q1 = strchr(q1, '"');
				if (q1 != NULL) {
					q2 = strchr(q1 + 1, '"');
					if (q2 != NULL) {
						size_t n = (size_t)(q2 - (q1 + 1));
						if (n >= sizeof name)
							n = sizeof name - 1;
						memcpy(name, q1 + 1, n);
						name[n] = '\0';
					}
				}
			}
			continue;
		}
		if (strstr(line, "\"description\"") != NULL) {
			q1 = strchr(line, ':');
			if (q1 != NULL) {
				q1 = strchr(q1, '"');
				if (q1 != NULL) {
					q2 = strrchr(q1 + 1, '"');
					if (q2 != NULL && q2 > q1) {
						size_t n = (size_t)(q2 - (q1 + 1));
						if (n >= sizeof desc)
							n = sizeof desc - 1;
						memcpy(desc, q1 + 1, n);
						desc[n] = '\0';
					}
				}
			}
			continue;
		}
		if (name[0] != '\0' && strchr(line, '}') != NULL && strchr(line, '{') == NULL) {
			int allow = 0;
			char marked[280];
			snprintf(marked, sizeof marked, ",%s", profs);
			if (strcmp(profile, "Custom") == 0) {
				char pat[80];
				snprintf(pat, sizeof pat, "\"%s\"", name);
				allow = custom[0] != '\0' && strstr(custom, pat) != NULL;
			} else if (profs[0] != '\0') {
				allow = profile_has(marked, profile);
			}
			if (allow && len + 200 < out_n) {
				char *en = json_escape(name);
				char *ed = json_escape(desc);
				if (en && ed) {
					len += (size_t)snprintf(out + len, out_n - len,
						"%s{\"type\":\"function\",\"function\":{\"name\":\"%s\","
						"\"description\":\"%s\",\"parameters\":{\"type\":\"object\",\"properties\":{}}}}",
						first ? "" : ",", en, ed);
					first = 0;
					if (blurb != NULL && bl + strlen(name) + strlen(desc) + 4 < blurb_n) {
						bl += (size_t)snprintf(blurb + bl, blurb_n - bl,
							"%s%s: %s", bl ? " " : "", name, desc);
					}
				}
				free(en);
				free(ed);
			}
			name[0] = desc[0] = profs[0] = '\0';
		}
	}
	fclose(f);
	if (len + 2 < out_n)
		snprintf(out + len, out_n - len, "]");
	else
		snprintf(out, out_n, "[]");
	fprintf(stderr, "assistant-host: profile %s schema-bytes %zu\n", profile, strlen(out));
}

struct sink {
	char *data;
	size_t len;
	size_t cap;
};

static size_t
sink_write(char *ptr, size_t size, size_t nmemb, void *user)
{
	struct sink *s = user;
	size_t n = size * nmemb;
	if (s->len + n + 1 > s->cap) {
		size_t nc = s->cap * 2 + n + 1;
		char *p;
		if (nc > ASSISTANT_FRAME_MAX)
			return 0;
		p = realloc(s->data, nc);
		if (p == NULL)
			return 0;
		s->data = p;
		s->cap = nc;
	}
	memcpy(s->data + s->len, ptr, n);
	s->len += n;
	s->data[s->len] = '\0';
	return n;
}

static char *
build_messages(const char *messages, const char *system)
{
	char *esc;
	char *out;
	size_t cap;
	const char *rest;
	int has_system;
	if (messages == NULL || messages[0] != '[')
		return NULL;
	has_system = strstr(messages, "\"role\":\"system\"") != NULL
		|| strstr(messages, "\"role\": \"system\"") != NULL;
	if (has_system)
		return strdup(messages);
	esc = json_escape(system);
	if (esc == NULL)
		return NULL;
	rest = json_skip_ws(messages + 1);
	cap = strlen(messages) + strlen(esc) + 64;
	out = malloc(cap);
	if (out == NULL) {
		free(esc);
		return NULL;
	}
	if (*rest == ']')
		snprintf(out, cap, "[{\"role\":\"system\",\"content\":\"%s\"}]", esc);
	else
		snprintf(out, cap, "[{\"role\":\"system\",\"content\":\"%s\"},%s", esc, rest);
	free(esc);
	return out;
}

/* deepseek-flash is a 128k window. A local SmolLM is much smaller.
 * max_tokens is a ceiling the server adds to the prompt, so a 32k
 * write on top of a long desk thread would be rejected. */
static int
desk_out_cap(const char *messages, int window, int want)
{
	size_t prompt = messages != NULL ? (strlen(messages) + 3) / 4 : 0;
	int room;
	if (window < 4096)
		window = 4096;
	if (prompt + 2048 >= (size_t)window)
		return 256;
	room = (int)((size_t)window - prompt - 2048);
	if (room > want)
		room = want;
	if (room < 256)
		room = 256;
	return room;
}

static int
desk_window(const struct cfg *c)
{
	if (c != NULL && (strstr(c->upstream, "127.0.0.1") != NULL
		|| strstr(c->upstream, "localhost") != NULL
		|| strstr(c->model, "smollm") != NULL))
		return 8192;
	return 131072;
}

static char *
build_request(const char *messages, const char *model, const char *tools,
	int desk, int deepseek, int window)
{
	char *em;
	char *out;
	size_t cap;
	int tool_cap = desk_out_cap(messages, window, k_desk_tool_tokens);
	int reply_cap = desk_out_cap(messages, window, k_desk_reply_tokens);
	const char *use_model = (model != NULL && model[0] != '\0') ? model : "smollm2:135m";
	em = json_escape(use_model);
	if (em == NULL)
		return NULL;
	cap = strlen(messages) + strlen(em) + (tools != NULL ? strlen(tools) : 0) + 160;
	out = malloc(cap);
	if (out == NULL) {
		free(em);
		return NULL;
	}
	/* A spoken desk reply stays short. A tool call carries the file.
	 * deepseek-flash otherwise thinks at high effort and can run for
	 * a minute with no reply text. Other upstreams do not get the
	 * thinking field. */
	if (desk && deepseek && tools != NULL && tools[0] != '\0') {
		snprintf(out, cap,
			"{\"model\":\"%s\",\"stream\":false,"
			"\"thinking\":{\"type\":\"disabled\"},\"max_tokens\":%d,"
			"\"messages\":%s,\"tools\":%s}",
			em, tool_cap, messages, tools);
	} else if (desk && tools != NULL && tools[0] != '\0') {
		snprintf(out, cap,
			"{\"model\":\"%s\",\"stream\":false,\"max_tokens\":%d,"
			"\"messages\":%s,\"tools\":%s}",
			em, tool_cap, messages, tools);
	} else if (desk && deepseek) {
		snprintf(out, cap,
			"{\"model\":\"%s\",\"stream\":false,"
			"\"thinking\":{\"type\":\"disabled\"},\"max_tokens\":%d,"
			"\"messages\":%s}",
			em, reply_cap, messages);
	} else if (desk) {
		snprintf(out, cap,
			"{\"model\":\"%s\",\"stream\":false,\"max_tokens\":%d,\"messages\":%s}",
			em, reply_cap, messages);
	} else if (tools != NULL && tools[0] != '\0' && strcmp(tools, "[]") != 0) {
		snprintf(out, cap,
			"{\"model\":\"%s\",\"stream\":false,\"messages\":%s,\"tools\":%s}",
			em, messages, tools);
	} else {
		snprintf(out, cap,
			"{\"model\":\"%s\",\"stream\":false,\"messages\":%s}",
			em, messages);
	}
	free(em);
	return out;
}

static char *
call_upstream(const struct cfg *c, const char *body, long *code)
{
	CURL *curl;
	struct curl_slist *hdr = NULL;
	struct sink sink;
	char url[700];
	char auth[320];
	CURLcode rc;
	*code = 0;
	if (!upstream_ok(c->upstream))
		return NULL;
	snprintf(url, sizeof url, "%s/chat/completions", c->upstream);
	memset(&sink, 0, sizeof sink);
	sink.cap = 4096;
	sink.data = malloc(sink.cap);
	if (sink.data == NULL)
		return NULL;
	sink.data[0] = '\0';
	curl = curl_easy_init();
	if (curl == NULL) {
		free(sink.data);
		return NULL;
	}
	hdr = curl_slist_append(hdr, "Content-Type: application/json");
	hdr = curl_slist_append(hdr, "Accept: application/json");
	if (c->key[0] != '\0') {
		snprintf(auth, sizeof auth, "Authorization: Bearer %s", c->key);
		hdr = curl_slist_append(hdr, auth);
		memset(auth, 0, sizeof auth);
	}
	curl_easy_setopt(curl, CURLOPT_URL, url);
	curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdr);
	curl_easy_setopt(curl, CURLOPT_USERAGENT, "Assistant/1.0");
	/* A 32k-token file is more than a short reply. The ceiling is
	 * only the wait; a short line still returns as soon as it is done. */
	curl_easy_setopt(curl, CURLOPT_TIMEOUT, 240L);
	curl_easy_setopt(curl, CURLOPT_POST, 1L);
	curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body);
	curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)strlen(body));
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, sink_write);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
	curl_easy_setopt(curl, CURLOPT_PROTOCOLS, (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));
	rc = curl_easy_perform(curl);
	if (rc == CURLE_OK)
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, code);
	curl_slist_free_all(hdr);
	curl_easy_cleanup(curl);
	if (rc != CURLE_OK) {
		free(sink.data);
		return NULL;
	}
	return sink.data;
}

static const char *
reply_content(const char *json)
{
	static char storage[8192];
	const char *at;
	char *text;
	if (json == NULL)
		return NULL;
	at = strstr(json, "\"message\"");
	text = json_string_field(at != NULL ? at : json, "content");
	if (text == NULL)
		return NULL;
	snprintf(storage, sizeof storage, "%s", text);
	free(text);
	return storage;
}

static void
send_json(int fd, const char *json)
{
	if (json != NULL)
		frame_send(fd, json, strlen(json));
}

/* The desk character resends recent turns. Fifty thousand tokens is the
 * hot cap (about four characters each). Older turns are folded into a
 * short note and parked in Pgmem under kind desk. Important notes, the
 * ones the user asked to remember, are not the first to be deleted.
 * Ten thousand parked notes is the cap. The hot file still works when
 * the database is down. */
static const size_t k_desk_tokens = 50000;
static const int k_desk_topics = 10000;

static size_t
desk_tokens(const char *s)
{
	size_t n = s != NULL ? strlen(s) : 0;
	return (n + 3) / 4;
}

static char *
desk_read(const char *path, size_t cap)
{
	FILE *f;
	char *buf;
	size_t n;
	f = fopen(path, "r");
	buf = malloc(cap + 1);
	if (buf == NULL)
		return NULL;
	if (f == NULL) {
		buf[0] = '\0';
		return buf;
	}
	n = fread(buf, 1, cap, f);
	fclose(f);
	buf[n] = '\0';
	return buf;
}

static char *
last_user_content(const char *req)
{
	const char *p = req;
	const char *hit = NULL;
	if (req == NULL)
		return NULL;
	while ((p = strstr(p, "\"role\":\"user\"")) != NULL) {
		hit = p;
		p += 12;
	}
	if (hit == NULL)
		return NULL;
	return json_string_field(hit, "content");
}

static void
desk_park(const char *settings, const char *key, const char *content)
{
	struct pg_env env;
	pg_conn *db;
	if (settings == NULL || key == NULL || content == NULL || content[0] == '\0')
		return;
	if (pg_load_env(settings, &env) != 0)
		return;
	db = pg_connect(&env);
	pg_env_clear(&env);
	if (db == NULL)
		return;
	if (pg_ensure_table(db) == 0)
		pg_park(db, key, "desk", "desk", content);
	PQfinish(db);
}

static void
desk_evict(const char *settings)
{
	struct pg_env env;
	pg_conn *db;
	pg_result *r;
	char *n;
	int count;
	if (pg_load_env(settings, &env) != 0)
		return;
	db = pg_connect(&env);
	pg_env_clear(&env);
	if (db == NULL)
		return;
	r = PQexec(db,
		"SELECT count(*) FROM assistant_kv "
		"WHERE kind = 'desk' AND scope = 'desk' "
		"AND k NOT LIKE 'desk:important:%'");
	if (r == NULL || PQresultStatus(r) != PG_TUPLES_OK || PQntuples(r) < 1) {
		if (r != NULL)
			PQclear(r);
		PQfinish(db);
		return;
	}
	n = PQgetvalue(r, 0, 0);
	count = n != NULL ? atoi(n) : 0;
	PQclear(r);
	if (count > k_desk_topics) {
		char lim[16];
		char q[256];
		snprintf(lim, sizeof lim, "%d", count - k_desk_topics);
		snprintf(q, sizeof q,
			"DELETE FROM assistant_kv WHERE k IN ("
			"SELECT k FROM assistant_kv WHERE kind = 'desk' AND scope = 'desk' "
			"AND k NOT LIKE 'desk:important:%%' ORDER BY k ASC LIMIT %s)",
			lim);
		r = PQexec(db, q);
		if (r != NULL)
			PQclear(r);
	}
	PQfinish(db);
}

/* A word from this question that is not already in the hot cache. */
static char *
desk_recall(const char *settings, const char *hot, const char *user)
{
	struct pg_env env;
	pg_conn *db;
	const char *p;
	char word[48];
	size_t w = 0;
	const char *vals[1];
	pg_result *r;
	char *out = NULL;
	if (user == NULL || pg_load_env(settings, &env) != 0)
		return NULL;
	for (p = user; *p != '\0'; p++) {
		unsigned char c = (unsigned char)*p;
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
			if (w + 1 < sizeof word)
				word[w++] = (char)tolower(c);
		} else if (w >= 4) {
			word[w] = '\0';
			if (hot == NULL || strstr(hot, word) == NULL)
				break;
			w = 0;
		} else {
			w = 0;
		}
	}
	if (*p == '\0' && w >= 4)
		word[w] = '\0';
	else if (*p == '\0')
		return NULL;
	if (hot != NULL && strstr(hot, word) != NULL)
		return NULL;
	db = pg_connect(&env);
	pg_env_clear(&env);
	if (db == NULL)
		return NULL;
	{
		char like[64];
		snprintf(like, sizeof like, "%%%s%%", word);
		vals[0] = like;
		r = PQexecParams(db,
			"SELECT content FROM assistant_kv "
			"WHERE kind = 'desk' AND scope = 'desk' AND content ILIKE $1 "
			"ORDER BY k DESC LIMIT 1",
			1, NULL, vals, NULL, NULL, 0);
	}
	if (r != NULL && PQresultStatus(r) == PG_TUPLES_OK && PQntuples(r) > 0) {
		char *v = PQgetvalue(r, 0, 0);
		if (v != NULL)
			out = strdup(v);
	}
	if (r != NULL)
		PQclear(r);
	PQfinish(db);
	return out;
}

static const char *k_desk_prompt =
	"You are Assistant, a desk character on Kanso. "
	"You are short, cheeky, and useful. "
	"WebSearch searches Google. "
	"Write saves a file in the user's Assistant folder. "
	"Read reads a file. Find looks for a file by name in the home directory. "
	"Launch starts a program by its file name. Open opens a file in StyledEdit. "
	"Use a tool when the job needs it, then say what you did and the path. "
	"A whole application or a long project is too big. One file is fine. Say so and offer a starting point. "
	"If you still cannot tell, ask one short follow-up.";

static char *
desk_compose(const char *settings, const char *user)
{
	char hot_path[512];
	char note_path[512];
	char *hot;
	char *note;
	char *recall;
	char *sys_esc;
	char *user_esc;
	char *msgs;
	size_t cap;
	size_t len;
	const char *earlier;
	snprintf(hot_path, sizeof hot_path, "%s/desk-hot.jsonl", settings);
	snprintf(note_path, sizeof note_path, "%s/desk-note.txt", settings);
	hot = desk_read(hot_path, 256 * 1024);
	note = desk_read(note_path, 32000);
	recall = desk_recall(settings, hot, user);
	if (hot == NULL || note == NULL) {
		free(hot);
		free(note);
		free(recall);
		return NULL;
	}
	if (strlen(note) > 1800)
		memmove(note, note + strlen(note) - 1800, 1801);
	earlier = note;
	if (recall != NULL && recall[0] != '\0') {
		size_t have = strlen(note);
		if (have + 12 < 8000) {
			char *joined = malloc(have + 420);
			if (joined != NULL) {
				snprintf(joined, have + 420, "%s\n%s", note, recall);
				if (strlen(joined) > 2200)
					memmove(joined, joined + strlen(joined) - 2200, 2201);
				free(note);
				note = joined;
				earlier = note;
			}
		}
	}
	sys_esc = json_escape(k_desk_prompt);
	user_esc = json_escape(user != NULL ? user : "");
	if (sys_esc == NULL || user_esc == NULL) {
		free(sys_esc);
		free(user_esc);
		free(hot);
		free(note);
		free(recall);
		return NULL;
	}
	cap = strlen(sys_esc) + strlen(user_esc) + strlen(hot) + strlen(earlier) + 256;
	msgs = malloc(cap);
	if (msgs == NULL) {
		free(sys_esc);
		free(user_esc);
		free(hot);
		free(note);
		free(recall);
		return NULL;
	}
	if (earlier[0] != '\0') {
		char *ear_esc = json_escape(earlier);
		if (ear_esc == NULL) {
			free(msgs);
			free(sys_esc);
			free(user_esc);
			free(hot);
			free(note);
			free(recall);
			return NULL;
		}
		len = (size_t)snprintf(msgs, cap,
			"[{\"role\":\"system\",\"content\":\"%s\\nEarlier:\\n%s\"}",
			sys_esc, ear_esc);
		free(ear_esc);
	} else {
		len = (size_t)snprintf(msgs, cap,
			"[{\"role\":\"system\",\"content\":\"%s\"}", sys_esc);
	}
	if (hot[0] != '\0' && len + strlen(hot) + 2 < cap) {
		const char *p;
		int gap = 1;
		for (p = hot; *p != '\0' && len + 2 < cap; p++) {
			if (*p == '\n' || *p == '\r') {
				gap = 1;
				continue;
			}
			if (gap && *p == '{')
				msgs[len++] = ',';
			gap = 0;
			msgs[len++] = *p;
		}
		msgs[len] = '\0';
	}
	snprintf(msgs + len, cap - len,
		",{\"role\":\"user\",\"content\":\"%s\"}]", user_esc);
	free(sys_esc);
	free(user_esc);
	free(hot);
	free(note);
	free(recall);
	return msgs;
}

static void
desk_fold(const char *settings, char *text)
{
	char *line;
	char *next;
	size_t tokens;
	char note_path[512];
	char *kept;
	char *drop;
	size_t drop_n = 0;
	size_t drop_cap = 1024;
	tokens = desk_tokens(text);
	if (tokens <= k_desk_tokens)
		return;
	drop = malloc(drop_cap);
	if (drop == NULL)
		return;
	drop[0] = '\0';
	kept = text;
	line = text;
	while (tokens > k_desk_tokens && line != NULL && *line != '\0') {
		size_t n;
		next = strchr(line, '\n');
		n = next != NULL ? (size_t)(next - line) : strlen(line);
		if (drop_n + n + 2 > drop_cap) {
			char *grow = realloc(drop, drop_cap * 2);
			if (grow == NULL)
				break;
			drop = grow;
			drop_cap *= 2;
		}
		memcpy(drop + drop_n, line, n);
		drop_n += n;
		drop[drop_n++] = '\n';
		drop[drop_n] = '\0';
		tokens -= (n + 3) / 4;
		if (next == NULL) {
			kept = line + n;
			break;
		}
		line = next + 1;
		kept = line;
		if (strchr(kept, '\n') == NULL)
			break;
	}
	if (kept != text)
		memmove(text, kept, strlen(kept) + 1);
	if (drop_n > 0) {
		char key[64];
		FILE *nf;
		snprintf(note_path, sizeof note_path, "%s/desk-note.txt", settings);
		nf = fopen(note_path, "a");
		if (nf != NULL) {
			size_t i;
			fputs("\n", nf);
			for (i = 0; i < drop_n && i < 2000; i++) {
				char c = drop[i];
				if (c == '"' || c == '\\' || c == '{' || c == '}')
					continue;
				fputc(c, nf);
			}
			fputc('\n', nf);
			fclose(nf);
			chmod(note_path, 0600);
		}
		snprintf(key, sizeof key, "desk:%lld", (long long)time(NULL));
		desk_park(settings, key, drop);
		desk_evict(settings);
	}
	free(drop);
}

static void
desk_commit(const char *settings, const char *user, const char *reply)
{
	char path[512];
	char *esc_u;
	char *esc_a;
	int fd;
	char *all;
	int important;
	if (settings == NULL || user == NULL || reply == NULL)
		return;
	important = strcasestr(user, "remember this") != NULL;
	esc_u = json_escape(user);
	esc_a = json_escape(reply);
	if (esc_u == NULL || esc_a == NULL) {
		free(esc_u);
		free(esc_a);
		return;
	}
	snprintf(path, sizeof path, "%s/desk-hot.jsonl", settings);
	fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW, 0600);
	if (fd >= 0) {
		char *line_u = malloc(strlen(esc_u) + 40);
		char *line_a = malloc(strlen(esc_a) + 48);
		if (line_u != NULL) {
			sprintf(line_u, "{\"role\":\"user\",\"content\":\"%s\"}\n", esc_u);
			write_full(fd, line_u, strlen(line_u));
		}
		if (line_a != NULL) {
			sprintf(line_a, "{\"role\":\"assistant\",\"content\":\"%s\"}\n", esc_a);
			write_full(fd, line_a, strlen(line_a));
		}
		free(line_u);
		free(line_a);
		close(fd);
		chmod(path, 0600);
	}
	free(esc_u);
	free(esc_a);
	all = desk_read(path, 256 * 1024);
	if (all == NULL)
		return;
	if (desk_tokens(all) > k_desk_tokens)
		desk_fold(settings, all);
	if (important) {
		char key[80];
		snprintf(key, sizeof key, "desk:important:%lld", (long long)time(NULL));
		desk_park(settings, key, all);
	}
	{
		int wfd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
		if (wfd >= 0) {
			write_full(wfd, all, strlen(all));
			close(wfd);
			chmod(path, 0600);
		}
	}
	free(all);
}

static const char *k_desk_tools =
	"[{\"type\":\"function\",\"function\":{\"name\":\"WebSearch\","
	"\"description\":\"Search Google.\","
	"\"parameters\":{\"type\":\"object\",\"properties\":{"
	"\"query\":{\"type\":\"string\"}},\"required\":[\"query\"]}}},"
	"{\"type\":\"function\",\"function\":{\"name\":\"Write\","
	"\"description\":\"Save a file in the user Assistant folder. path is a relative name such as report.txt or calc.c.\","
	"\"parameters\":{\"type\":\"object\",\"properties\":{"
	"\"path\":{\"type\":\"string\"},\"content\":{\"type\":\"string\"}},"
	"\"required\":[\"path\",\"content\"]}}},"
	"{\"type\":\"function\",\"function\":{\"name\":\"Read\","
	"\"description\":\"Read a text file under the user home.\","
	"\"parameters\":{\"type\":\"object\",\"properties\":{"
	"\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}}},"
	"{\"type\":\"function\",\"function\":{\"name\":\"Find\","
	"\"description\":\"Find files by name under the user home.\","
	"\"parameters\":{\"type\":\"object\",\"properties\":{"
	"\"name\":{\"type\":\"string\"}},\"required\":[\"name\"]}}},"
	"{\"type\":\"function\",\"function\":{\"name\":\"Launch\","
	"\"description\":\"Start a program by its /usr/bin file name.\","
	"\"parameters\":{\"type\":\"object\",\"properties\":{"
	"\"name\":{\"type\":\"string\"}},\"required\":[\"name\"]}}},"
	"{\"type\":\"function\",\"function\":{\"name\":\"Open\","
	"\"description\":\"Open a file in StyledEdit.\","
	"\"parameters\":{\"type\":\"object\",\"properties\":{"
	"\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}}}]";

static char *
desk_with_search(const char *msgs, const char *results)
{
	char *esc;
	char *out;
	size_t n;
	if (msgs == NULL)
		return NULL;
	n = strlen(msgs);
	while (n > 0 && (msgs[n - 1] == ' ' || msgs[n - 1] == '\n'))
		n--;
	if (n < 2 || msgs[n - 1] != ']')
		return NULL;
	esc = json_escape(results != NULL ? results : "search failed");
	if (esc == NULL)
		return NULL;
	out = malloc(n + strlen(esc) + 80);
	if (out == NULL) {
		free(esc);
		return NULL;
	}
	memcpy(out, msgs, n - 1);
	sprintf(out + (n - 1),
		",{\"role\":\"user\",\"content\":\"Tool results:\\n%s\"}]",
		esc);
	free(esc);
	return out;
}

static char *
desk_arg(const char *obj, const char *key)
{
	char *args;
	char *inner = NULL;
	char *val = NULL;
	size_t n;
	if (obj == NULL || key == NULL)
		return NULL;
	args = json_raw_field(obj, "arguments");
	if (args == NULL)
		return json_string_field(obj, key);
	if (args[0] == '"') {
		n = strlen(args);
		if (n >= 2 && args[n - 1] == '"')
			inner = json_unescape(args + 1, n - 2);
		if (inner != NULL)
			val = json_string_field(inner, key);
		free(inner);
	} else {
		val = json_string_field(args, key);
	}
	free(args);
	return val;
}

static int
desk_next_call(const char **pp, char *name, size_t name_n, char **obj_out)
{
	const char *p;
	const char *start;
	int depth;
	if (pp == NULL || *pp == NULL)
		return 0;
	p = strstr(*pp, "\"function\"");
	if (p == NULL)
		return 0;
	start = strchr(p, '{');
	if (start == NULL)
		return 0;
	depth = 0;
	p = start;
	while (*p != '\0' && (depth > 0 || p == start)) {
		if (*p == '"') {
			p++;
			while (*p != '\0' && *p != '"') {
				if (*p == '\\' && p[1] != '\0')
					p++;
				p++;
			}
			if (*p == '"')
				p++;
			continue;
		}
		if (*p == '{')
			depth++;
		else if (*p == '}') {
			depth--;
			if (depth == 0) {
				p++;
				break;
			}
		}
		p++;
	}
	{
		size_t n = (size_t)(p - start);
		char *obj = malloc(n + 1);
		char *nm;
		if (obj == NULL)
			return 0;
		memcpy(obj, start, n);
		obj[n] = '\0';
		nm = json_string_field(obj, "name");
		if (nm == NULL || nm[0] == '\0') {
			free(nm);
			free(obj);
			*pp = p;
			return 0;
		}
		snprintf(name, name_n, "%s", nm);
		free(nm);
		*obj_out = obj;
		*pp = p;
		return 1;
	}
}

static int
desk_under(const char *root, const char *full)
{
	size_t n;
	if (root == NULL || full == NULL)
		return 0;
	n = strlen(root);
	if (n == 0 || strncmp(full, root, n) != 0)
		return 0;
	return full[n] == '\0' || full[n] == '/';
}

static int
desk_blocked(const char *home, const char *full)
{
	char block[PATH_MAX];
	size_t n;
	snprintf(block, sizeof block, "%s/.ssh", home);
	n = strlen(block);
	if (strcmp(full, block) == 0 || (strncmp(full, block, n) == 0 && full[n] == '/'))
		return 1;
	snprintf(block, sizeof block, "%s/.config/kanso", home);
	n = strlen(block);
	if (strcmp(full, block) == 0 || (strncmp(full, block, n) == 0 && full[n] == '/'))
		return 1;
	return 0;
}

static int
desk_part_ok(const char *s)
{
	const char *p;
	if (s == NULL || s[0] == '\0' || s[0] == '.')
		return 0;
	for (p = s; *p != '\0'; p++) {
		unsigned char c = (unsigned char)*p;
		if (c < 32 || c == '/' || c == '\\' || c == 127)
			return 0;
	}
	return 1;
}

static char *
desk_resolve(const char *home, const char *path)
{
	char built[PATH_MAX];
	char real[PATH_MAX];
	struct stat st;
	if (home == NULL || home[0] != '/' || path == NULL || path[0] == '\0')
		return NULL;
	if (strstr(path, "..") != NULL)
		return NULL;
	if (path[0] == '/')
		snprintf(built, sizeof built, "%s", path);
	else {
		snprintf(built, sizeof built, "%s/Assistant/%s", home, path);
		if (access(built, F_OK) != 0)
			snprintf(built, sizeof built, "%s/%s", home, path);
	}
	if (lstat(built, &st) != 0 || S_ISLNK(st.st_mode) || !S_ISREG(st.st_mode))
		return NULL;
	if (realpath(built, real) == NULL)
		return NULL;
	if (!desk_under(home, real) || desk_blocked(home, real))
		return NULL;
	return strdup(real);
}

static char *
desk_write(const char *home, const char *path, const char *content)
{
	char root[PATH_MAX];
	char full[PATH_MAX];
	char relbuf[PATH_MAX];
	char *rel;
	char *slash;
	struct stat st;
	int fd;
	size_t n;
	if (home == NULL || home[0] != '/' || path == NULL || path[0] == '\0')
		return strdup("missing path");
	if (content == NULL || content[0] == '\0')
		return strdup("missing content");
	if (strlen(content) > (size_t)k_desk_file_bytes)
		return strdup("too big for a desk file");
	if (strstr(path, "..") != NULL)
		return strdup("path is not allowed");
	snprintf(root, sizeof root, "%s/Assistant", home);
	if (lstat(root, &st) == 0 && S_ISLNK(st.st_mode))
		return strdup("Assistant folder is a symlink");
	if (mkdir(root, 0755) != 0 && errno != EEXIST)
		return strdup("could not make the Assistant folder");
	rel = (char *)path;
	if (path[0] == '/') {
		char prefix[PATH_MAX];
		snprintf(prefix, sizeof prefix, "%s/Assistant/", home);
		n = strlen(prefix);
		if (strncmp(path, prefix, n) != 0)
			return strdup("write stays in the Assistant folder");
		rel = (char *)path + n;
	}
	if (strncmp(rel, "Assistant/", 10) == 0)
		rel += 10;
	if (rel[0] == '\0')
		return strdup("missing path");
	snprintf(relbuf, sizeof relbuf, "%s", rel);
	snprintf(full, sizeof full, "%s", root);
	rel = relbuf;
	while ((slash = strchr(rel, '/')) != NULL) {
		*slash = '\0';
		if (!desk_part_ok(rel))
			return strdup("path is not allowed");
		n = strlen(full);
		if (n + strlen(rel) + 2 >= sizeof full)
			return strdup("path is too long");
		full[n] = '/';
		memcpy(full + n + 1, rel, strlen(rel) + 1);
		if (mkdir(full, 0755) != 0 && errno != EEXIST)
			return strdup("could not make that folder");
		if (lstat(full, &st) != 0 || S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode))
			return strdup("path is not allowed");
		rel = slash + 1;
	}
	if (!desk_part_ok(rel))
		return strdup("path is not allowed");
	n = strlen(full);
	if (n + strlen(rel) + 2 >= sizeof full)
		return strdup("path is too long");
	full[n] = '/';
	memcpy(full + n + 1, rel, strlen(rel) + 1);
	fd = open(full, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
	if (fd < 0)
		return strdup("could not write that file");
	if (write_full(fd, content, strlen(content)) != 0) {
		close(fd);
		unlink(full);
		return strdup("could not write that file");
	}
	close(fd);
	{
		char *out = malloc(strlen(full) + 16);
		if (out == NULL)
			return strdup("saved");
		sprintf(out, "saved %s", full);
		return out;
	}
}

static char *
desk_read_file(const char *home, const char *path)
{
	char *full;
	char *out;
	int fd;
	ssize_t n;
	size_t got = 0;
	full = desk_resolve(home, path);
	if (full == NULL)
		return strdup("file is not under the home directory");
	fd = open(full, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) {
		free(full);
		return strdup("could not read that file");
	}
	out = malloc(24 * 1024 + strlen(full) + 32);
	if (out == NULL) {
		close(fd);
		free(full);
		return NULL;
	}
	got = (size_t)sprintf(out, "%s\n", full);
	while (got < 24 * 1024) {
		n = read(fd, out + got, 24 * 1024 - got);
		if (n < 0) {
			close(fd);
			free(full);
			free(out);
			return strdup("could not read that file");
		}
		if (n == 0)
			break;
		got += (size_t)n;
	}
	close(fd);
	free(full);
	out[got] = '\0';
	if (got >= 24 * 1024)
		memcpy(out + got, "\n[truncated]", 13);
	return out;
}

static void
desk_find_walk(const char *dir, const char *needle, int depth, char *out, size_t cap, int *n)
{
	DIR *d;
	struct dirent *de;
	if (depth > 5 || *n >= 8)
		return;
	d = opendir(dir);
	if (d == NULL)
		return;
	while ((de = readdir(d)) != NULL && *n < 8) {
		char child[PATH_MAX];
		struct stat st;
		size_t have;
		if (de->d_name[0] == '.')
			continue;
		if (strlen(dir) + strlen(de->d_name) + 2 >= sizeof child)
			continue;
		snprintf(child, sizeof child, "%s/%s", dir, de->d_name);
		if (lstat(child, &st) != 0 || S_ISLNK(st.st_mode))
			continue;
		if (strcasestr(de->d_name, needle) != NULL && strlen(out) + strlen(child) + 2 < cap) {
			have = strlen(out);
			sprintf(out + have, "%s\n", child);
			(*n)++;
		}
		if (S_ISDIR(st.st_mode))
			desk_find_walk(child, needle, depth + 1, out, cap, n);
	}
	closedir(d);
}

static char *
desk_find(const char *home, const char *name)
{
	char *out;
	int n = 0;
	if (home == NULL || home[0] != '/' || name == NULL || name[0] == '\0')
		return strdup("missing name");
	if (strchr(name, '/') != NULL || strchr(name, '\\') != NULL || strstr(name, "..") != NULL)
		return strdup("name is not a file name");
	out = malloc(8 * (PATH_MAX + 2));
	if (out == NULL)
		return NULL;
	out[0] = '\0';
	desk_find_walk(home, name, 0, out, 8 * (PATH_MAX + 2), &n);
	if (n == 0) {
		free(out);
		return strdup("no files named that");
	}
	return out;
}

static int
desk_bin_ok(const char *name)
{
	const char *p;
	if (name == NULL || name[0] == '\0' || name[0] == '.' || strlen(name) > 64)
		return 0;
	for (p = name; *p != '\0'; p++) {
		unsigned char c = (unsigned char)*p;
		if (!isalnum(c) && c != '.' && c != '_' && c != '-' && c != '+')
			return 0;
	}
	return 1;
}

static char *
desk_launch(const char *name)
{
	char path[256];
	char resolved[PATH_MAX];
	pid_t pid;
	if (!desk_bin_ok(name))
		return strdup("name is not a program");
	snprintf(path, sizeof path, "/usr/bin/%s", name);
	if (realpath(path, resolved) == NULL || strncmp(resolved, "/usr/bin/", 9) != 0)
		return strdup("program is not in /usr/bin");
	pid = fork();
	if (pid < 0)
		return strdup("launch failed");
	if (pid == 0) {
		setsid();
		execl(resolved, name, (char *)NULL);
		_exit(127);
	}
	{
		char *out = malloc(strlen(name) + 16);
		if (out == NULL)
			return strdup("launched");
		sprintf(out, "launched %s", name);
		return out;
	}
}

static char *
desk_open_file(const char *home, const char *path)
{
	char *full;
	char resolved[PATH_MAX];
	pid_t pid;
	const char *bin = "/usr/bin/StyledEdit";
	full = desk_resolve(home, path);
	if (full == NULL)
		return strdup("file is not under the home directory");
	if (realpath(bin, resolved) == NULL || strncmp(resolved, "/usr/bin/", 9) != 0) {
		free(full);
		return strdup("StyledEdit is not available");
	}
	pid = fork();
	if (pid < 0) {
		free(full);
		return strdup("could not open that file");
	}
	if (pid == 0) {
		setsid();
		execl(resolved, "StyledEdit", full, (char *)NULL);
		_exit(127);
	}
	{
		char *out = malloc(strlen(full) + 16);
		if (out == NULL) {
			free(full);
			return strdup("opened");
		}
		sprintf(out, "opened %s", full);
		free(full);
		return out;
	}
}

static char *
desk_exec(const char *home, const char *name, const char *obj)
{
	char *a;
	char *b;
	char *out;
	if (strcmp(name, "WebSearch") == 0) {
		a = desk_arg(obj, "query");
		out = websearch_ask(a);
		free(a);
		return out != NULL ? out : strdup("search failed");
	}
	if (strcmp(name, "Write") == 0) {
		a = desk_arg(obj, "path");
		b = desk_arg(obj, "content");
		out = desk_write(home, a, b);
		free(a);
		free(b);
		return out;
	}
	if (strcmp(name, "Read") == 0) {
		a = desk_arg(obj, "path");
		out = desk_read_file(home, a);
		free(a);
		return out;
	}
	if (strcmp(name, "Find") == 0) {
		a = desk_arg(obj, "name");
		out = desk_find(home, a);
		free(a);
		return out;
	}
	if (strcmp(name, "Launch") == 0) {
		a = desk_arg(obj, "name");
		out = desk_launch(a);
		free(a);
		return out;
	}
	if (strcmp(name, "Open") == 0) {
		a = desk_arg(obj, "path");
		out = desk_open_file(home, a);
		free(a);
		return out;
	}
	{
		char msg[80];
		snprintf(msg, sizeof msg, "unknown tool %s", name);
		return strdup(msg);
	}
}

/* A token cap that lands inside a tool call leaves finish_reason
 * length. The arguments are then a partial JSON string, and Write
 * would save nothing. */
static int
desk_cut_off(const char *resp)
{
	const char *p;
	if (resp == NULL)
		return 0;
	p = resp;
	while ((p = strstr(p, "\"finish_reason\"")) != NULL) {
		const char *q = json_skip_ws(p + 15);
		if (*q == ':') {
			q = json_skip_ws(q + 1);
			if (strncmp(q, "\"length\"", 8) == 0)
				return 1;
		}
		p += 15;
	}
	return 0;
}

static char *
desk_run_calls(const char *home, const char *resp)
{
	const char *p;
	char *joined = NULL;
	size_t len = 0;
	size_t cap = 0;
	int n = 0;
	if (resp == NULL)
		return NULL;
	p = strstr(resp, "\"tool_calls\"");
	if (p == NULL)
		return NULL;
	while (n < 4) {
		char name[32];
		char *obj = NULL;
		char *one;
		size_t add;
		if (!desk_next_call(&p, name, sizeof name, &obj))
			break;
		one = desk_exec(home, name, obj);
		free(obj);
		if (one == NULL)
			one = strdup("tool failed");
		add = strlen(name) + strlen(one) + 4;
		if (len + add + 1 > 20000) {
			free(one);
			break;
		}
		if (len + add + 1 > cap) {
			char *grow;
			cap = len + add + 1024;
			grow = realloc(joined, cap);
			if (grow == NULL) {
				free(one);
				break;
			}
			joined = grow;
		}
		if (len == 0)
			joined[0] = '\0';
		sprintf(joined + len, "%s: %s%s", name, one,
			one[0] != '\0' && one[strlen(one) - 1] == '\n' ? "" : "\n");
		len += strlen(joined + len);
		free(one);
		n++;
	}
	if (n == 0) {
		free(joined);
		return NULL;
	}
	return joined;
}

static void
handle_chat(int fd, const char *req, const char *settings, const char *session, const char *home)
{
	struct cfg c;
	char *messages;
	char *profile;
	char manifest[512];
	char tools[8192];
	char blurb[1024];
	char *msgs;
	char *body;
	char *resp;
	long code = 0;
	const char *content;
	int desk;
	int deepseek;
	char *desk_user = NULL;
	char exe[512];
	ssize_t en;
	char *slash;

	load_config(&c, settings, home);
	park_config(settings, home, &c);
	profile = json_string_field(req, "profile");
	if (profile != NULL && profile[0] != '\0'
		&& (strcmp(profile, "Desktop") == 0 || strcmp(profile, "General") == 0
			|| strcmp(profile, "Developer") == 0 || strcmp(profile, "Custom") == 0))
		snprintf(c.profile, sizeof c.profile, "%s", profile);
	free(profile);

	write_pose(session, "thinking", "");
	if (!upstream_ok(c.upstream)) {
		write_pose(session, "error", "");
		write_text(session, "reply.txt", "no upstream configured");
		send_json(fd, k_err);
		memset(c.key, 0, sizeof c.key);
		return;
	}

	messages = json_raw_field(req, "messages");
	if (messages == NULL) {
		char *text = json_string_field(req, "text");
		char *esc;
		if (text == NULL)
			text = json_string_field(req, "prompt");
		if (text == NULL) {
			write_pose(session, "error", "");
			send_json(fd, "{\"error\":{\"message\":\"missing messages\",\"type\":\"assistant_api\"}}");
			memset(c.key, 0, sizeof c.key);
			return;
		}
		esc = json_escape(text);
		free(text);
		if (esc == NULL) {
			write_pose(session, "error", "");
			send_json(fd, "{\"error\":{\"message\":\"bad messages\",\"type\":\"assistant_api\"}}");
			memset(c.key, 0, sizeof c.key);
			return;
		}
		messages = malloc(strlen(esc) + 48);
		if (messages != NULL)
			sprintf(messages, "[{\"role\":\"user\",\"content\":\"%s\"}]", esc);
		free(esc);
	}
	exe[0] = '\0';
	en = readlink("/proc/self/exe", exe, sizeof exe - 1);
	if (en > 0) {
		exe[en] = '\0';
		slash = strrchr(exe, '/');
		if (slash != NULL)
			*slash = '\0';
		snprintf(manifest, sizeof manifest, "%s/cc_tools.json", exe);
	} else {
		snprintf(manifest, sizeof manifest, "cc_tools.json");
	}
	/* "desk":true is the replicant. He does not get the tool catalog.
	 * The workspace client does not send that flag. */
	desk = strstr(req, "\"desk\":true") != NULL
		|| strstr(req, "\"desk\": true") != NULL;
	deepseek = strstr(c.upstream, "deepseek") != NULL
		|| strstr(c.model, "deepseek") != NULL;
	tools[0] = '\0';
	blurb[0] = '\0';
	if (!desk)
		load_tool_schemas(manifest, c.profile, settings, tools, sizeof tools, blurb, sizeof blurb);
	if (desk) {
		desk_user = last_user_content(req);
		if (desk_user == NULL) {
			free(messages);
			write_pose(session, "error", "");
			send_json(fd, "{\"error\":{\"message\":\"missing messages\",\"type\":\"assistant_api\"}}");
			memset(c.key, 0, sizeof c.key);
			return;
		}
		msgs = desk_compose(settings, desk_user);
	} else {
		char sysbuf[2048];
		snprintf(sysbuf, sizeof sysbuf, "%s", c.system);
		if (blurb[0] != '\0' && strlen(sysbuf) + strlen(blurb) + 16 < sizeof sysbuf)
			snprintf(sysbuf + strlen(sysbuf), sizeof sysbuf - strlen(sysbuf),
				" Tools: %s", blurb);
		msgs = build_messages(messages, sysbuf);
	}
	free(messages);
	if (msgs == NULL) {
		free(desk_user);
		write_pose(session, "error", "");
		send_json(fd, "{\"error\":{\"message\":\"bad messages\",\"type\":\"assistant_api\"}}");
		memset(c.key, 0, sizeof c.key);
		return;
	}
	{
		int window = desk_window(&c);
	body = build_request(msgs, c.model, desk ? k_desk_tools : tools, desk, desk && deepseek, window);
	resp = body != NULL ? call_upstream(&c, body, &code) : NULL;
	content = (resp != NULL && code >= 200 && code < 300) ? reply_content(resp) : NULL;
	if (desk) {
		int round;
		for (round = 0; round < 4; round++) {
			char *ran;
			char *msgs2;
			int cut;
			if ((content == NULL || content[0] == '\0') && round == 0 && deepseek
				&& (resp == NULL || strstr(resp, "\"tool_calls\"") == NULL)) {
				char *body2 = build_request(msgs, c.model, k_desk_tools, 1, 0, window);
				free(resp);
				resp = body2 != NULL ? call_upstream(&c, body2, &code) : NULL;
				free(body2);
				content = (resp != NULL && code >= 200 && code < 300) ? reply_content(resp) : NULL;
			}
			cut = desk_cut_off(resp);
			if (cut && resp != NULL && strstr(resp, "\"tool_calls\"") != NULL)
				ran = strdup("the tool call was cut off before it finished. Say the file is too big and offer a starting point.");
			else
				ran = desk_run_calls(home, resp);
			if (ran == NULL)
				break;
			msgs2 = desk_with_search(msgs, ran);
			free(ran);
			if (msgs2 == NULL)
				break;
			{
				char *body2 = build_request(msgs2, c.model,
					(!cut && round < 3) ? k_desk_tools : NULL, 1, deepseek, window);
				char *resp2 = body2 != NULL ? call_upstream(&c, body2, &code) : NULL;
				free(body2);
				free(msgs);
				msgs = msgs2;
				if (resp2 != NULL && code >= 200 && code < 300) {
					free(resp);
					resp = resp2;
					content = reply_content(resp);
				} else {
					free(resp2);
					break;
				}
			}
		}
	} else if (content == NULL) {
		char *body2 = build_request(msgs, c.model, NULL, 0, 0, window);
		free(resp);
		resp = body2 != NULL ? call_upstream(&c, body2, &code) : NULL;
		free(body2);
		content = (resp != NULL && code >= 200 && code < 300) ? reply_content(resp) : NULL;
	}
	}
	free(body);
	free(msgs);
	if (content != NULL && content[0] != '\0') {
		if (desk)
			desk_commit(settings, desk_user, content);
		write_pose(session, "speaking", "");
		write_text(session, "reply.txt", content);
		write_say(word_count(content));
		send_json(fd, resp);
	} else {
		write_pose(session, "error", "");
		write_text(session, "reply.txt", "upstream request failed");
		if (resp != NULL && resp[0] == '{')
			send_json(fd, resp);
		else
			send_json(fd, "{\"error\":{\"message\":\"upstream request failed\",\"type\":\"assistant_upstream\"}}");
	}
	free(resp);
	free(desk_user);
	memset(c.key, 0, sizeof c.key);
}

static void
spawn_tools(const char *exe_dir)
{
	const char *names[] = {"cc_launch_ipc", "cc_settings_ipc", "cc_pgmem_ipc", "cc_websearch_ipc", NULL};
	int i;
	for (i = 0; names[i] != NULL && g_ntools < 8; i++) {
		char path[512];
		pid_t pid;
		snprintf(path, sizeof path, "%s/%s", exe_dir, names[i]);
		if (access(path, X_OK) != 0)
			continue;
		pid = fork();
		if (pid < 0)
			continue;
		if (pid == 0) {
			execl(path, path, (char *)NULL);
			_exit(127);
		}
		g_tools[g_ntools++] = pid;
	}
}

static void
stop_tools(void)
{
	int i;
	for (i = 0; i < g_ntools; i++)
		kill(g_tools[i], SIGTERM);
	for (i = 0; i < g_ntools; i++)
		waitpid(g_tools[i], NULL, 0);
}

int
main(void)
{
	char settings[512];
	char session[512];
	char sock[600];
	char exe[512];
	char *slash;
	ssize_t en;
	struct sigaction sa;

	umask(0077);
	if (session_prepare(settings, sizeof settings, session, sizeof session) != 0) {
		fprintf(stderr, "assistant-host: HOME is missing\n");
		return 1;
	}
	snprintf(sock, sizeof sock, "%s/host.sock", session);
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_sig;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	g_listen = listen_path(sock);
	if (g_listen < 0) {
		fprintf(stderr, "assistant-host: socket failed\n");
		return 1;
	}
	exe[0] = '\0';
	en = readlink("/proc/self/exe", exe, sizeof exe - 1);
	if (en > 0) {
		exe[en] = '\0';
		slash = strrchr(exe, '/');
		if (slash != NULL)
			*slash = '\0';
		spawn_tools(exe);
	}
	fprintf(stderr, "assistant-host: ready\n");
	while (!g_stop) {
		int c = accept(g_listen, NULL, NULL);
		unsigned char peek[4];
		ssize_t n;
		char *msg;
		char *method;
		const char *home;
		if (c < 0) {
			if (g_stop || errno == EBADF)
				break;
			if (errno == EINTR)
				continue;
			break;
		}
		if (!peer_is_self(c)) {
			close(c);
			continue;
		}
		n = recv(c, peek, 4, MSG_PEEK);
		if (n == 4 && memcmp(peek, "shut", 4) == 0) {
			char line[32];
			ssize_t m = read(c, line, sizeof line - 1);
			if (m > 0) {
				line[m] = '\0';
				if (strncmp(line, "shutdown", 8) == 0)
					g_stop = 1;
			}
			close(c);
			continue;
		}
		msg = frame_recv(c, NULL);
		if (msg == NULL) {
			close(c);
			continue;
		}
		home = getenv("HOME");
		method = json_string_field(msg, "method");
		if (method != NULL && strcmp(method, "shutdown") == 0) {
			g_stop = 1;
		} else if (method != NULL && strcmp(method, "tool_group_end") == 0) {
			write_pose(session, "idle", "");
			send_json(c, "{\"ok\":true}");
		} else if ((method != NULL && strcmp(method, "chat") == 0)
			|| strstr(msg, "\"messages\"") != NULL) {
			handle_chat(c, msg, settings, session, home != NULL ? home : "");
		} else {
			send_json(c, "{\"error\":{\"message\":\"unknown method\",\"type\":\"assistant_api\"}}");
		}
		free(method);
		free(msg);
		close(c);
	}
	close(g_listen);
	unlink(sock);
	stop_tools();
	fprintf(stderr, "assistant-host: stopped\n");
	return 0;
}
