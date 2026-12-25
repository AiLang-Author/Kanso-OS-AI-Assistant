/* Public park, pickup, search, project.info, and task_end.
 * The database name comes from pg.env. Nothing here is logged.
 */
#include "pg.h"

#include <string.h>

static void
send_raw(int fd, const char *json)
{
	frame_send(fd, json, strlen(json));
}

static void
send_content(int fd, const char *id, int ok, const char *text, int is_error)
{
	char *eid = NULL;
	char *et = json_escape(text != NULL ? text : "");
	char buf[8192];
	if (et == NULL)
		return;
	if (id != NULL && id[0] != '\0')
		eid = json_escape(id);
	if (eid != NULL) {
		snprintf(buf, sizeof buf,
			"{\"method\":\"result\",\"id\":\"%s\",\"ok\":%s,\"%s\":\"%s\"}",
			eid, ok ? "true" : "false", is_error ? "error" : "content", et);
	} else {
		snprintf(buf, sizeof buf,
			"{\"method\":\"result\",\"ok\":%s,\"%s\":\"%s\"}",
			ok ? "true" : "false", is_error ? "error" : "content", et);
	}
	send_raw(fd, buf);
	free(eid);
	free(et);
}

static void
handle(int fd, const char *req)
{
	char *method = json_string_field(req, "method");
	char *id = json_string_field(req, "id");
	const char *schema =
		"{\"method\":\"schema_response\",\"schema\":{\"name\":\"Pgmem\","
		"\"description\":\"Read or store persistent memory\","
		"\"input_schema\":{\"type\":\"object\",\"properties\":{"
		"\"op\":{\"type\":\"string\"},\"key\":{\"type\":\"string\"},"
		"\"kind\":{\"type\":\"string\"},\"scope\":{\"type\":\"string\"},"
		"\"content\":{\"type\":\"string\"},\"query\":{\"type\":\"string\"}}}}}";
	char settings[512];
	char session[512];
	struct pg_env env;
	pg_conn *db;
	char *args;
	char *op;

	if (method != NULL && strcmp(method, "schema") == 0) {
		send_raw(fd, schema);
		free(method);
		free(id);
		return;
	}
	args = json_raw_field(req, "args");
	op = json_string_field(args != NULL ? args : req, "op");
	if (session_prepare(settings, sizeof settings, session, sizeof session) != 0
		|| pg_load_env(settings, &env) != 0) {
		send_content(fd, id, 0, "store unavailable", 1);
		free(args);
		free(op);
		free(method);
		free(id);
		return;
	}
	db = pg_connect(&env);
	pg_env_clear(&env);
	if (db == NULL || pg_ensure_table(db) != 0) {
		if (db != NULL)
			PQfinish(db);
		send_content(fd, id, 0, "store unavailable", 1);
		free(args);
		free(op);
		free(method);
		free(id);
		return;
	}
	if (op == NULL) {
		send_content(fd, id, 0, "missing op", 1);
	} else if (strcmp(op, "park") == 0) {
		char *key = json_string_field(args != NULL ? args : req, "key");
		char *kind = json_string_field(args != NULL ? args : req, "kind");
		char *scope = json_string_field(args != NULL ? args : req, "scope");
		char *content = json_string_field(args != NULL ? args : req, "content");
		if (key == NULL || content == NULL || strlen(content) > 256 * 1024)
			send_content(fd, id, 0, "park refused", 1);
		else if (pg_park(db, key, kind, scope, content) != 0)
			send_content(fd, id, 0, "park failed", 1);
		else
			send_content(fd, id, 1, "parked", 0);
		free(key);
		free(kind);
		free(scope);
		free(content);
	} else if (strcmp(op, "pickup") == 0) {
		char *key = json_string_field(args != NULL ? args : req, "key");
		char *scope = json_string_field(args != NULL ? args : req, "scope");
		char *content = key != NULL ? pg_pickup(db, key, scope) : NULL;
		if (content == NULL)
			send_content(fd, id, 0, "not found", 1);
		else
			send_content(fd, id, 1, content, 0);
		free(content);
		free(key);
		free(scope);
	} else if (strcmp(op, "search") == 0) {
		char *query = json_string_field(args != NULL ? args : req, "query");
		char *kind = json_string_field(args != NULL ? args : req, "kind");
		char *scope = json_string_field(args != NULL ? args : req, "scope");
		char *rows = pg_search_rows(db, query, kind, scope);
		if (rows == NULL) {
			send_content(fd, id, 0, "search failed", 1);
		} else {
			char *buf = malloc(strlen(rows) + 64);
			if (buf != NULL) {
				sprintf(buf, "{\"method\":\"result\",\"ok\":true,\"rows\":%s}", rows);
				send_raw(fd, buf);
				free(buf);
			}
			free(rows);
		}
		free(query);
		free(kind);
		free(scope);
	} else if (strcmp(op, "project.info") == 0) {
		char *content = pg_pickup(db, "__prompt__", NULL);
		send_content(fd, id, 1, content != NULL ? content : "no project prompt", 0);
		free(content);
	} else if (strcmp(op, "task_end") == 0) {
		char *task = json_string_field(args != NULL ? args : req, "task_id");
		char *status = json_string_field(args != NULL ? args : req, "status");
		char *result_key = json_string_field(args != NULL ? args : req, "result_key");
		char key[160];
		char body[512];
		snprintf(key, sizeof key, "task:%s", task != NULL ? task : "");
		snprintf(body, sizeof body, "%s %s",
			status != NULL ? status : "", result_key != NULL ? result_key : "");
		if (pg_park(db, key, "task", "persistent", body) != 0)
			send_content(fd, id, 0, "task_end failed", 1);
		else
			send_content(fd, id, 1, "ok", 0);
		free(task);
		free(status);
		free(result_key);
	} else {
		send_content(fd, id, 0, "unsupported op", 1);
	}
	PQfinish(db);
	free(args);
	free(op);
	free(method);
	free(id);
}

int
main(void)
{
	int fd = listen_abstract("assistant/Pgmem");
	if (fd < 0) {
		fprintf(stderr, "cc_pgmem_ipc: listen failed\n");
		return 1;
	}
	fprintf(stderr, "cc_pgmem_ipc: ready\n");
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
