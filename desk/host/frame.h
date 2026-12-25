/* Length-prefixed JSON frames and the per-user session socket.
 * The directory comes from HOME. An environment variable cannot move it.
 */
#ifndef ASSISTANT_FRAME_H
#define ASSISTANT_FRAME_H

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define ASSISTANT_FRAME_MAX (1024 * 1024)

static int
write_full(int fd, const void *buf, size_t n)
{
	const char *p = buf;
	size_t off = 0;
	while (off < n) {
		ssize_t w = write(fd, p + off, n - off);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (w == 0)
			return -1;
		off += (size_t)w;
	}
	return 0;
}

static int
read_full(int fd, void *buf, size_t n)
{
	char *p = buf;
	size_t off = 0;
	while (off < n) {
		ssize_t r = read(fd, p + off, n - off);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (r == 0)
			return -1;
		off += (size_t)r;
	}
	return 0;
}

static int
frame_send(int fd, const char *msg, size_t n)
{
	unsigned char hdr[4];
	if (n == 0 || n > ASSISTANT_FRAME_MAX)
		return -1;
	hdr[0] = (unsigned char)((n >> 24) & 255);
	hdr[1] = (unsigned char)((n >> 16) & 255);
	hdr[2] = (unsigned char)((n >> 8) & 255);
	hdr[3] = (unsigned char)(n & 255);
	if (write_full(fd, hdr, 4) != 0)
		return -1;
	return write_full(fd, msg, n);
}

static char *
frame_recv(int fd, size_t *out_n)
{
	unsigned char hdr[4];
	size_t n;
	char *buf;
	if (read_full(fd, hdr, 4) != 0)
		return NULL;
	n = ((size_t)hdr[0] << 24) | ((size_t)hdr[1] << 16)
		| ((size_t)hdr[2] << 8) | (size_t)hdr[3];
	if (n == 0 || n > ASSISTANT_FRAME_MAX)
		return NULL;
	buf = malloc(n + 1);
	if (buf == NULL)
		return NULL;
	if (read_full(fd, buf, n) != 0) {
		free(buf);
		return NULL;
	}
	buf[n] = '\0';
	if (out_n != NULL)
		*out_n = n;
	return buf;
}

static int
peer_is_self(int fd)
{
	struct ucred cred;
	socklen_t len = sizeof cred;
	memset(&cred, 0, sizeof cred);
	if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0)
		return 0;
	return cred.uid == getuid();
}

static int
mkdir_mode(const char *path, mode_t mode, int force_mode)
{
	if (mkdir(path, mode) != 0 && errno != EEXIST)
		return -1;
	if (force_mode && chmod(path, mode) != 0)
		return -1;
	return 0;
}

/* Parents stay 0755. Only the Assistant directory and the session are 0700. */
static int
session_prepare(char *settings, size_t settings_n, char *session, size_t session_n)
{
	const char *home = getenv("HOME");
	char conf[512];
	char kanso[512];
	if (home == NULL || home[0] != '/' || strstr(home, "/..") != NULL)
		return -1;
	if (strcmp(home, "/") == 0 || strlen(home) > 400)
		return -1;
	snprintf(conf, sizeof conf, "%s/.config", home);
	snprintf(kanso, sizeof kanso, "%s/.config/kanso", home);
	snprintf(settings, settings_n, "%s/.config/kanso/assistant", home);
	snprintf(session, session_n, "%s/session", settings);
	if (mkdir_mode(conf, 0755, 0) != 0 && errno != EEXIST)
		return -1;
	if (mkdir_mode(kanso, 0755, 0) != 0 && errno != EEXIST)
		return -1;
	if (mkdir_mode(settings, 0700, 1) != 0)
		return -1;
	if (mkdir_mode(session, 0700, 1) != 0)
		return -1;
	return 0;
}

static int
listen_path(const char *path)
{
	int fd;
	struct sockaddr_un addr;
	if (strlen(path) >= sizeof addr.sun_path)
		return -1;
	unlink(path);
	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	memset(&addr, 0, sizeof addr);
	addr.sun_family = AF_UNIX;
	memcpy(addr.sun_path, path, strlen(path) + 1);
	if (bind(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
		close(fd);
		return -1;
	}
	if (chmod(path, 0600) != 0 || listen(fd, 8) != 0) {
		close(fd);
		unlink(path);
		return -1;
	}
	return fd;
}

static int
connect_path(const char *path)
{
	int fd;
	struct sockaddr_un addr;
	if (strlen(path) >= sizeof addr.sun_path)
		return -1;
	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	memset(&addr, 0, sizeof addr);
	addr.sun_family = AF_UNIX;
	memcpy(addr.sun_path, path, strlen(path) + 1);
	if (connect(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static int
listen_abstract(const char *name)
{
	int fd;
	struct sockaddr_un addr;
	size_t n = strlen(name);
	socklen_t len;
	if (n == 0 || n > 100)
		return -1;
	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	memset(&addr, 0, sizeof addr);
	addr.sun_family = AF_UNIX;
	addr.sun_path[0] = '\0';
	memcpy(addr.sun_path + 1, name, n);
	len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + n);
	if (bind(fd, (struct sockaddr *)&addr, len) != 0
		|| listen(fd, 8) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static int
mode_is(const char *path, mode_t want)
{
	struct stat st;
	if (stat(path, &st) != 0)
		return 0;
	return (st.st_mode & 0777) == want;
}

#endif
