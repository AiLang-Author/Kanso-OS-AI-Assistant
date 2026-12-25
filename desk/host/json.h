/* Small JSON field readers. Enough for the frames this service already speaks. */
#ifndef ASSISTANT_JSON_H
#define ASSISTANT_JSON_H

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *
json_skip_ws(const char *s)
{
	while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
		s++;
	return s;
}

static const char *
json_skip_value(const char *p)
{
	if (*p == '"') {
		p++;
		while (*p && *p != '"') {
			if (*p == '\\' && p[1])
				p += 2;
			else
				p++;
		}
		if (*p == '"')
			p++;
		return p;
	}
	if (*p == '{' || *p == '[') {
		char open = *p;
		char close = open == '{' ? '}' : ']';
		int depth = 1;
		p++;
		while (*p && depth > 0) {
			if (*p == '"') {
				p++;
				while (*p && *p != '"') {
					if (*p == '\\' && p[1])
						p += 2;
					else
						p++;
				}
				if (*p == '"')
					p++;
				continue;
			}
			if (*p == open)
				depth++;
			else if (*p == close)
				depth--;
			if (depth > 0)
				p++;
			else
				p++;
		}
		return p;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']'
		&& *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t')
		p++;
	return p;
}

static char *
json_unescape(const char *s, size_t n)
{
	char *out = malloc(n + 1);
	size_t i = 0;
	size_t w = 0;
	if (out == NULL)
		return NULL;
	while (i < n) {
		if (s[i] == '\\' && i + 1 < n) {
			char c = s[i + 1];
			if (c == 'n')
				out[w++] = '\n';
			else if (c == 'r')
				out[w++] = '\r';
			else if (c == 't')
				out[w++] = '\t';
			else
				out[w++] = c;
			i += 2;
			continue;
		}
		out[w++] = s[i++];
	}
	out[w] = '\0';
	return out;
}

static char *
json_escape(const char *s)
{
	size_t n = 0;
	const char *p;
	char *out;
	char *w;
	if (s == NULL)
		s = "";
	for (p = s; *p; p++) {
		if (*p == '"' || *p == '\\' || *p == '\n' || *p == '\r')
			n += 2;
		else
			n += 1;
	}
	out = malloc(n + 1);
	if (out == NULL)
		return NULL;
	w = out;
	for (p = s; *p; p++) {
		if (*p == '"' || *p == '\\') {
			*w++ = '\\';
			*w++ = *p;
		} else if (*p == '\n') {
			*w++ = '\\';
			*w++ = 'n';
		} else if (*p == '\r') {
			*w++ = '\\';
			*w++ = 'r';
		} else {
			*w++ = *p;
		}
	}
	*w = '\0';
	return out;
}

/* Raw JSON value, including quotes or brackets. */
static char *
json_raw_field(const char *json, const char *key)
{
	char pat[96];
	const char *p;
	if (json == NULL || key == NULL)
		return NULL;
	snprintf(pat, sizeof pat, "\"%s\"", key);
	p = json;
	while ((p = strstr(p, pat)) != NULL) {
		const char *q = json_skip_ws(p + strlen(pat));
		const char *end;
		char *out;
		size_t n;
		if (*q != ':') {
			p += 1;
			continue;
		}
		q = json_skip_ws(q + 1);
		end = json_skip_value(q);
		if (end == q) {
			p += 1;
			continue;
		}
		n = (size_t)(end - q);
		out = malloc(n + 1);
		if (out == NULL)
			return NULL;
		memcpy(out, q, n);
		out[n] = '\0';
		return out;
	}
	return NULL;
}

static char *
json_string_field_from(const char *json, const char *key)
{
	char *raw;
	char *out;
	size_t n;
	if (json == NULL)
		return NULL;
	raw = json_raw_field(json, key);
	if (raw == NULL || raw[0] != '"') {
		free(raw);
		return NULL;
	}
	n = strlen(raw);
	if (n < 2 || raw[n - 1] != '"') {
		free(raw);
		return NULL;
	}
	out = json_unescape(raw + 1, n - 2);
	free(raw);
	return out;
}

static char *
json_string_field(const char *json, const char *key)
{
	return json_string_field_from(json, key);
}

#endif
