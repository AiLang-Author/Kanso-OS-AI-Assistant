/* One web search via local SearXNG JSON API. Result titles and URLs.
 * The caller frees the returned text. No query is logged.
 */
#ifndef ASSISTANT_WEBSEARCH_H
#define ASSISTANT_WEBSEARCH_H

#include "json.h"

#include <curl/curl.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct ws_sink {
	char *data;
	size_t len;
	size_t cap;
};

static size_t
ws_write(void *ptr, size_t size, size_t nmemb, void *userdata)
{
	struct ws_sink *s = userdata;
	size_t n = size * nmemb;
	size_t room;
	size_t take;
	/* A short return aborts the transfer. Past the cap, discard and keep going. */
	if (s->len >= s->cap)
		return n;
	room = s->cap - s->len;
	take = n > room ? room : n;
	memcpy(s->data + s->len, ptr, take);
	s->len += take;
	s->data[s->len] = '\0';
	return n;
}

static char *
ws_fetch_url(const char *url)
{
	CURL *curl;
	struct ws_sink sink;
	struct curl_slist *hdr = NULL;
	CURLcode rc;
	long code = 0;

	sink.cap = 200000;
	sink.len = 0;
	sink.data = malloc(sink.cap + 1);
	if (sink.data == NULL)
		return NULL;
	sink.data[0] = '\0';

	curl = curl_easy_init();
	if (curl == NULL) {
		free(sink.data);
		return NULL;
	}
	hdr = curl_slist_append(hdr, "Accept: application/json");
	hdr = curl_slist_append(hdr, "X-Real-IP: 127.0.0.1");
	curl_easy_setopt(curl, CURLOPT_URL, url);
	curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 2L);
	curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
	curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdr);
	curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, ws_write);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
	curl_easy_setopt(curl, CURLOPT_PROTOCOLS, (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));
	rc = curl_easy_perform(curl);
	curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
	curl_slist_free_all(hdr);
	curl_easy_cleanup(curl);

	if (rc != CURLE_OK || code < 200 || code >= 300 || sink.len == 0) {
		free(sink.data);
		return NULL;
	}
	return sink.data;
}

static void
ws_urlencode(const char *q, char *dst, size_t cap)
{
	const char *p;
	size_t i = 0;
	for (p = q; *p && i + 4 < cap; p++) {
		unsigned char c = (unsigned char)*p;
		if (isalnum(c) || c == '-' || c == '_' || c == '.')
			dst[i++] = (char)c;
		else if (c == ' ')
			dst[i++] = '+';
		else
			i += (size_t)sprintf(dst + i, "%%%02X", c);
	}
	dst[i] = '\0';
}

static int
ws_parse_results(const char *json, char *out, size_t out_cap)
{
	char *arr = json_raw_field(json, "results");
	const char *p;
	size_t len = 0;
	int found = 0;

	if (arr == NULL || arr[0] != '[') {
		free(arr);
		return 0;
	}
	out[0] = '\0';
	p = json_skip_ws(arr + 1);
	while (*p && *p != ']' && found < 4) {
		const char *end = json_skip_value(p);
		if (end == p)
			break;
		if (*p == '{') {
			size_t n = (size_t)(end - p);
			char *item = malloc(n + 1);
			if (item != NULL) {
				char *link;
				char *title;
				memcpy(item, p, n);
				item[n] = '\0';
				link = json_string_field(item, "url");
				title = json_string_field(item, "title");
				if (link != NULL &&
				    (strncmp(link, "http://", 7) == 0 || strncmp(link, "https://", 8) == 0) &&
				    strstr(out, link) == NULL) {
					const char *t = (title != NULL && title[0] != '\0') ? title : link;
					char line[700];
					int wrote = snprintf(line, sizeof line, "%d. %.180s\n%.480s\n",
						found + 1, t, link);
					if (wrote > 0 && len + (size_t)wrote < out_cap - 1) {
						memcpy(out + len, line, (size_t)wrote);
						len += (size_t)wrote;
						out[len] = '\0';
						found++;
					}
				}
				free(link);
				free(title);
				free(item);
			}
		}
		p = json_skip_ws(end);
		if (*p == ',')
			p = json_skip_ws(p + 1);
	}
	free(arr);
	return found;
}

static char *
websearch_query(const char *q)
{
	const char *env_url = getenv("SEARXNG_URL");
	const char *bases[3];
	char encoded[600];
	char url[800];
	char *body = NULL;
	char *out;
	int nbases = 0;
	int i;
	int found;

	if (q == NULL || q[0] == '\0')
		return strdup("empty query");

	ws_urlencode(q, encoded, sizeof encoded);
	if (env_url != NULL && env_url[0] != '\0') {
		bases[nbases++] = env_url;
	} else {
		bases[nbases++] = "http://127.0.0.1:8888";
		bases[nbases++] = "http://10.0.2.2:8888";
	}

	for (i = 0; i < nbases; i++) {
		snprintf(url, sizeof url, "%s/search?format=json&q=%s", bases[i], encoded);
		body = ws_fetch_url(url);
		if (body != NULL)
			break;
	}
	if (body == NULL)
		return strdup("search failed");

	out = malloc(2400);
	if (out == NULL) {
		free(body);
		return NULL;
	}
	found = ws_parse_results(body, out, 2400);
	free(body);
	if (found == 0)
		snprintf(out, 2400, "no results");
	return out;
}

static char *
websearch_ask(const char *q)
{
	return websearch_query(q);
}

#endif
