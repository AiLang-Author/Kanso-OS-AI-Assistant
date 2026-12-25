/* Launch is an allowlist exec. It is not a shell. */
#include "frame.h"
#include "json.h"

#include <ctype.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>

static int
name_ok(const char *name)
{
	const char *p;
	if (name == NULL || name[0] == '\0' || name[0] == '.')
		return 0;
	if (strlen(name) > 64)
		return 0;
	for (p = name; *p; p++) {
		if (!isalnum((unsigned char)*p) && *p != '.' && *p != '_' && *p != '-' && *p != '+')
			return 0;
	}
	return 1;
}

static int
allowed(const char *settings, const char *name)
{
	char path[512];
	FILE *f;
	char line[128];
	snprintf(path, sizeof path, "%s/launch-allow.txt", settings);
	if (!mode_is(path, 0600))
		return 0;
	f = fopen(path, "r");
	if (f == NULL)
		return 0;
	while (fgets(line, sizeof line, f) != NULL) {
		char *nl = strchr(line, '\n');
		if (nl)
			*nl = '\0';
		if (line[0] == '\0' || line[0] == '#')
			continue;
		if (strcmp(line, name) == 0) {
			fclose(f);
			return 1;
		}
	}
	fclose(f);
	return 0;
}

static void
send_result(int fd, const char *id, int ok, const char *text)
{
	char *eid = NULL;
	char *et = json_escape(text != NULL ? text : "");
	char buf[1024];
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

static void
handle(int fd, const char *req)
{
	char *method = json_string_field(req, "method");
	char *id = json_string_field(req, "id");
	const char *schema =
		"{\"method\":\"schema_response\",\"schema\":{\"name\":\"Launch\","
		"\"description\":\"Launch an application by name\","
		"\"input_schema\":{\"type\":\"object\",\"properties\":{"
		"\"name\":{\"type\":\"string\",\"description\":\"Application name\"}},"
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
		char settings[512];
		char session[512];
		char path[256];
		char resolved[PATH_MAX];
		pid_t pid;
		free(args);
		if (session_prepare(settings, sizeof settings, session, sizeof session) != 0
			|| !name_ok(name) || !allowed(settings, name)) {
			send_result(fd, id, 0, "name is not on the allowlist");
			free(name);
			free(method);
			free(id);
			return;
		}
		snprintf(path, sizeof path, "/usr/bin/%s", name);
		if (realpath(path, resolved) == NULL
			|| strncmp(resolved, "/usr/bin/", 9) != 0) {
			send_result(fd, id, 0, "application is not in /usr/bin");
			free(name);
			free(method);
			free(id);
			return;
		}
		pid = fork();
		if (pid < 0) {
			send_result(fd, id, 0, "launch failed");
		} else if (pid == 0) {
			setsid();
			execl(resolved, name, (char *)NULL);
			_exit(127);
		} else {
			char msg[160];
			snprintf(msg, sizeof msg, "launched %s", name);
			send_result(fd, id, 1, msg);
		}
		free(name);
	}
	free(method);
	free(id);
}

int
main(void)
{
	int fd = listen_abstract("assistant/Launch");
	if (fd < 0) {
		fprintf(stderr, "cc_launch_ipc: listen failed\n");
		return 1;
	}
	fprintf(stderr, "cc_launch_ipc: ready\n");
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
