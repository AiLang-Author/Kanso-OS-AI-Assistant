/* WebSearch tool. One query in, a few titles and links out.
 * Socket: @assistant/WebSearch
 */
#include "frame.h"
#include "json.h"
#include "websearch.h"

#include <errno.h>
#include <string.h>
#include <unistd.h>

static void
send_result(int fd, const char *id, int ok, const char *text)
{
	char *eid = NULL;
	char *et = json_escape(text != NULL ? text : "");
	char *buf;
	if (et == NULL)
		return;
	if (id != NULL && id[0] != '\0')
		eid = json_escape(id);
	buf = malloc(strlen(et) + (eid != NULL ? strlen(eid) : 0) + 80);
	if (buf == NULL) {
		free(eid);
		free(et);
		return;
	}
	if (eid != NULL) {
		sprintf(buf, "{\"method\":\"result\",\"id\":\"%s\",\"ok\":%s,\"%s\":\"%s\"}",
			eid, ok ? "true" : "false", ok ? "content" : "error", et);
	} else {
		sprintf(buf, "{\"method\":\"result\",\"ok\":%s,\"%s\":\"%s\"}",
			ok ? "true" : "false", ok ? "content" : "error", et);
	}
	frame_send(fd, buf, strlen(buf));
	free(buf);
	free(eid);
	free(et);
}

static void
handle(int fd, const char *req)
{
	char *method = json_string_field(req, "method");
	char *id = json_string_field(req, "id");
	const char *schema =
		"{\"method\":\"schema_response\",\"schema\":{\"name\":\"WebSearch\","
		"\"description\":\"Search Google and return a few titles and links\","
		"\"input_schema\":{\"type\":\"object\",\"properties\":{"
		"\"query\":{\"type\":\"string\",\"description\":\"Search words\"}},"
		"\"required\":[\"query\"]}}}";
	if (method != NULL && strcmp(method, "schema") == 0) {
		frame_send(fd, schema, strlen(schema));
		free(method);
		free(id);
		return;
	}
	{
		char *args = json_raw_field(req, "args");
		char *query = json_string_field(args != NULL ? args : req, "query");
		char *text;
		free(args);
		if (query == NULL || query[0] == '\0') {
			send_result(fd, id, 0, "missing query");
			free(query);
			free(method);
			free(id);
			return;
		}
		text = websearch_ask(query);
		send_result(fd, id, text != NULL && strcmp(text, "search failed") != 0, text);
		free(text);
		free(query);
	}
	free(method);
	free(id);
}

int
main(void)
{
	int fd = listen_abstract("assistant/WebSearch");
	if (fd < 0) {
		fprintf(stderr, "cc_websearch_ipc: listen failed\n");
		return 1;
	}
	fprintf(stderr, "cc_websearch_ipc: ready\n");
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
