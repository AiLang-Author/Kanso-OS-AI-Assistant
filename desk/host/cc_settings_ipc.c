/* Settings writes mode-600 files. It does not open the database.
 * Names that carry a key, token, or secret are refused.
 */
#include "frame.h"
#include "json.h"

#include <ctype.h>
#include <fcntl.h>

static int
forbidden(const char *name)
{
	char buf[128];
	size_t i;
	if (name == NULL)
		return 1;
	for (i = 0; name[i] && i + 1 < sizeof buf; i++)
		buf[i] = (char)tolower((unsigned char)name[i]);
	buf[i] = '\0';
	if (strstr(buf, "key") || strstr(buf, "token") || strstr(buf, "secret")
		|| strstr(buf, "password") || strstr(buf, "credential"))
		return 1;
	return strcmp(buf, "profile") != 0 && strcmp(buf, "model") != 0
		&& strcmp(buf, "upstream") != 0;
}

static void
send_result(int fd, const char *id, int ok, const char *text)
{
	char *eid = NULL;
	char *et = json_escape(text != NULL ? text : "");
	char buf[2048];
	if (id != NULL && id[0] != '\0')
		eid = json_escape(id);
	if (et == NULL) {
		free(eid);
		return;
	}
	if (eid != NULL) {
		snprintf(buf, sizeof buf,
			"{\"method\":\"result\",\"id\":\"%s\",\"ok\":%s,\"%s\":\"%s\"}",
			eid, ok ? "true" : "false", ok ? "content" : "error", et);
	} else {
		snprintf(buf, sizeof buf,
			"{\"method\":\"result\",\"ok\":%s,\"%s\":\"%s\"}",
			ok ? "true" : "false", ok ? "content" : "error", et);
	}
	frame_send(fd, buf, strlen(buf));
	free(eid);
	free(et);
}

static int
write_setting(const char *settings, const char *name, const char *value)
{
	char path[512];
	char tmp[512];
	int fd;
	snprintf(path, sizeof path, "%s/%s.txt", settings, name);
	snprintf(tmp, sizeof tmp, "%s/%s.txt.tmp", settings, name);
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
	if (fd < 0)
		return -1;
	if (write_full(fd, value, strlen(value)) != 0 || write_full(fd, "\n", 1) != 0) {
		close(fd);
		unlink(tmp);
		return -1;
	}
	close(fd);
	if (rename(tmp, path) != 0)
		return -1;
	chmod(path, 0600);
	return 0;
}

static void
handle(int fd, const char *req)
{
	char *method = json_string_field(req, "method");
	char *id = json_string_field(req, "id");
	const char *schema =
		"{\"method\":\"schema_response\",\"schema\":{\"name\":\"Settings\","
		"\"description\":\"Read or change an Assistant setting\","
		"\"input_schema\":{\"type\":\"object\",\"properties\":{"
		"\"name\":{\"type\":\"string\"},\"value\":{\"type\":\"string\"}},"
		"\"required\":[\"name\"]}}}";
	if (method != NULL && strcmp(method, "schema") == 0) {
		frame_send(fd, schema, strlen(schema));
		free(method);
		free(id);
		return;
	}
	{
		char *args = json_raw_field(req, "args");
		char *name = json_string_field(args != NULL ? args : req, "name");
		char *value = json_string_field(args != NULL ? args : req, "value");
		char settings[512];
		char session[512];
		free(args);
		if (session_prepare(settings, sizeof settings, session, sizeof session) != 0
			|| forbidden(name)) {
			send_result(fd, id, 0, "setting name is refused");
			free(name);
			free(value);
			free(method);
			free(id);
			return;
		}
		if (value != NULL) {
			if (strchr(value, '\n') != NULL || strlen(value) > 500) {
				send_result(fd, id, 0, "setting value is refused");
			} else if (write_setting(settings, name, value) != 0) {
				send_result(fd, id, 0, "setting was not saved");
			} else {
				send_result(fd, id, 1, "saved");
			}
		} else {
			char path[512];
			char buf[512];
			FILE *f;
			snprintf(path, sizeof path, "%s/%s.txt", settings, name);
			buf[0] = '\0';
			if (mode_is(path, 0600)) {
				f = fopen(path, "r");
				if (f != NULL) {
					if (fgets(buf, sizeof buf, f) == NULL)
						buf[0] = '\0';
					fclose(f);
				}
			}
			send_result(fd, id, 1, buf);
		}
		free(name);
		free(value);
	}
	free(method);
	free(id);
}

int
main(void)
{
	int fd = listen_abstract("assistant/Settings");
	if (fd < 0) {
		fprintf(stderr, "cc_settings_ipc: listen failed\n");
		return 1;
	}
	fprintf(stderr, "cc_settings_ipc: ready\n");
	for (;;) {
		int c = accept(fd, NULL, NULL);
		char *msg;
		if (c < 0) {
			if (errno == EINTR)
				continue;
			return 1;
		}
		if (!peer_is_self(c)) {
			close(c);
			continue;
		}
		while ((msg = frame_recv(c, NULL)) != NULL) {
			handle(c, msg);
			free(msg);
		}
		close(c);
	}
}
