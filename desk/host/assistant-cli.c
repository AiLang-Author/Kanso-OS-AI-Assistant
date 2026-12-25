/* Terminal client. Same length-prefixed socket as the other front ends.
 * It does not open the model port.
 */
#include "frame.h"
#include "json.h"

#include <fcntl.h>
#include <sys/time.h>

static int
session_sock(char *sock, size_t n)
{
	char settings[512];
	char session[512];
	if (session_prepare(settings, sizeof settings, session, sizeof session) != 0)
		return -1;
	if (snprintf(sock, n, "%s/host.sock", session) >= (int)n)
		return -1;
	return 0;
}

int
main(int argc, char **argv)
{
	char sock[600];
	char *text;
	size_t i;
	size_t len;
	char *esc;
	char *body;
	int fd;
	char *resp;
	char *content;
	char *err;
	char *type;
	struct timeval tv;

	if (argc < 2) {
		fprintf(stderr, "usage: assistant-cli [--shutdown] <message>\n");
		return 2;
	}
	if (session_sock(sock, sizeof sock) != 0) {
		fprintf(stderr, "assistant-cli: HOME is missing\n");
		return 1;
	}
	fd = connect_path(sock);
	if (fd < 0) {
		fprintf(stderr, "assistant-cli: host is not running\n");
		return 1;
	}
	tv.tv_sec = 120;
	tv.tv_usec = 0;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	if (strcmp(argv[1], "--shutdown") == 0) {
		if (write_full(fd, "shutdown\n", 9) != 0) {
			close(fd);
			return 1;
		}
		close(fd);
		return 0;
	}
	len = 0;
	for (i = 1; i < (size_t)argc; i++)
		len += strlen(argv[i]) + 1;
	text = malloc(len + 1);
	if (text == NULL)
		return 1;
	text[0] = '\0';
	for (i = 1; i < (size_t)argc; i++) {
		if (i > 1)
			strcat(text, " ");
		strcat(text, argv[i]);
	}
	esc = json_escape(text);
	free(text);
	if (esc == NULL)
		return 1;
	body = malloc(strlen(esc) + 96);
	if (body == NULL) {
		free(esc);
		return 1;
	}
	sprintf(body,
		"{\"method\":\"chat\",\"profile\":\"Desktop\",\"messages\":[{\"role\":\"user\",\"content\":\"%s\"}]}",
		esc);
	free(esc);
	if (frame_send(fd, body, strlen(body)) != 0) {
		free(body);
		close(fd);
		fprintf(stderr, "assistant-cli: send failed\n");
		return 1;
	}
	free(body);
	resp = frame_recv(fd, NULL);
	close(fd);
	if (resp == NULL) {
		fprintf(stderr, "assistant-cli: no reply\n");
		return 1;
	}
	content = json_string_field(strstr(resp, "\"message\"") != NULL
		? strstr(resp, "\"message\"") : resp, "content");
	if (content != NULL) {
		printf("%s\n", content);
		free(content);
		free(resp);
		return 0;
	}
	err = json_string_field(resp, "message");
	type = json_string_field(resp, "type");
	if (err != NULL)
		fprintf(stderr, "assistant-cli: %s\n", err);
	else
		fprintf(stderr, "assistant-cli: no content\n");
	free(err);
	free(resp);
	if (type != NULL && strcmp(type, "assistant_upstream") == 0) {
		free(type);
		return 3;
	}
	free(type);
	return 1;
}
