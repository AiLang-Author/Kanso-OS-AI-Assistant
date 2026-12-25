/* Public park, pickup, and search against the database named in pg.env.
 * The database name is not compiled into this file. Passwords are not logged.
 */
#ifndef ASSISTANT_PG_H
#define ASSISTANT_PG_H

#include "frame.h"
#include "json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned int pg_oid;
typedef struct pg_conn pg_conn;
typedef struct pg_result pg_result;

pg_conn *PQconnectdb(const char *conninfo);
void PQfinish(pg_conn *conn);
int PQstatus(const pg_conn *conn);
char *PQerrorMessage(const pg_conn *conn);
pg_result *PQexec(pg_conn *conn, const char *query);
pg_result *PQexecParams(pg_conn *conn, const char *command, int nParams,
	const pg_oid *paramTypes, const char *const *paramValues,
	const int *paramLengths, const int *paramFormats, int resultFormat);
int PQresultStatus(const pg_result *res);
int PQntuples(const pg_result *res);
char *PQgetvalue(const pg_result *res, int row, int col);
void PQclear(pg_result *res);

#define PG_CONN_OK 0
#define PG_COMMAND_OK 1
#define PG_TUPLES_OK 2

struct pg_env {
	char host[128];
	char port[16];
	char db[64];
	char user[64];
	char pass[128];
};

static void
pg_env_clear(struct pg_env *e)
{
	memset(e, 0, sizeof *e);
}

static int
pg_load_env(const char *settings_dir, struct pg_env *e)
{
	char path[512];
	FILE *f;
	char line[512];
	pg_env_clear(e);
	snprintf(path, sizeof path, "%s/pg.env", settings_dir);
	if (!mode_is(path, 0600))
		return -1;
	f = fopen(path, "r");
	if (f == NULL)
		return -1;
	while (fgets(line, sizeof line, f) != NULL) {
		char *val;
		char *nl = strchr(line, '\n');
		if (nl)
			*nl = '\0';
		if (line[0] == '\0' || line[0] == '#')
			continue;
		val = strchr(line, '=');
		if (val == NULL)
			continue;
		*val++ = '\0';
		if (strcmp(line, "PGHOST") == 0)
			snprintf(e->host, sizeof e->host, "%s", val);
		else if (strcmp(line, "PGPORT") == 0)
			snprintf(e->port, sizeof e->port, "%s", val);
		else if (strcmp(line, "PGDATABASE") == 0)
			snprintf(e->db, sizeof e->db, "%s", val);
		else if (strcmp(line, "PGUSER") == 0)
			snprintf(e->user, sizeof e->user, "%s", val);
		else if (strcmp(line, "PGPASSWORD") == 0)
			snprintf(e->pass, sizeof e->pass, "%s", val);
	}
	fclose(f);
	if (e->host[0] == '\0' || e->db[0] == '\0' || e->user[0] == '\0') {
		pg_env_clear(e);
		return -1;
	}
	if (e->port[0] == '\0')
		snprintf(e->port, sizeof e->port, "5432");
	return 0;
}

static pg_conn *
pg_connect(const struct pg_env *e)
{
	char info[640];
	pg_conn *c;
	if (e->pass[0] != '\0') {
		snprintf(info, sizeof info,
			"host=%s port=%s dbname=%s user=%s password=%s",
			e->host, e->port, e->db, e->user, e->pass);
	} else {
		snprintf(info, sizeof info,
			"host=%s port=%s dbname=%s user=%s",
			e->host, e->port, e->db, e->user);
	}
	c = PQconnectdb(info);
	memset(info, 0, sizeof info);
	if (c == NULL || PQstatus(c) != PG_CONN_OK) {
		if (c != NULL)
			PQfinish(c);
		return NULL;
	}
	return c;
}

static int
pg_ensure_table(pg_conn *c)
{
	pg_result *r = PQexec(c,
		"CREATE TABLE IF NOT EXISTS assistant_kv ("
		"k text NOT NULL, "
		"kind text NOT NULL DEFAULT '', "
		"scope text NOT NULL DEFAULT '', "
		"content text NOT NULL DEFAULT '', "
		"PRIMARY KEY (k, scope))");
	int ok;
	if (r == NULL)
		return -1;
	ok = PQresultStatus(r) == PG_COMMAND_OK;
	PQclear(r);
	return ok ? 0 : -1;
}

static int
pg_park(pg_conn *c, const char *key, const char *kind, const char *scope,
	const char *content)
{
	const char *vals[4];
	pg_result *r;
	int ok;
	vals[0] = key != NULL ? key : "";
	vals[1] = kind != NULL ? kind : "";
	vals[2] = scope != NULL ? scope : "";
	vals[3] = content != NULL ? content : "";
	r = PQexecParams(c,
		"INSERT INTO assistant_kv (k, kind, scope, content) "
		"VALUES ($1, $2, $3, $4) "
		"ON CONFLICT (k, scope) DO UPDATE SET "
		"kind = EXCLUDED.kind, content = EXCLUDED.content",
		4, NULL, vals, NULL, NULL, 0);
	if (r == NULL)
		return -1;
	ok = PQresultStatus(r) == PG_COMMAND_OK;
	PQclear(r);
	return ok ? 0 : -1;
}

static char *
pg_pickup(pg_conn *c, const char *key, const char *scope)
{
	const char *vals[2];
	pg_result *r;
	char *out = NULL;
	vals[0] = key != NULL ? key : "";
	vals[1] = scope != NULL ? scope : "";
	if (scope != NULL && scope[0] != '\0') {
		r = PQexecParams(c,
			"SELECT content FROM assistant_kv WHERE k = $1 AND scope = $2",
			2, NULL, vals, NULL, NULL, 0);
	} else {
		r = PQexecParams(c,
			"SELECT content FROM assistant_kv WHERE k = $1 LIMIT 1",
			1, NULL, vals, NULL, NULL, 0);
	}
	if (r == NULL)
		return NULL;
	if (PQresultStatus(r) == PG_TUPLES_OK && PQntuples(r) > 0) {
		char *v = PQgetvalue(r, 0, 0);
		if (v != NULL)
			out = strdup(v);
	}
	PQclear(r);
	return out;
}

static char *
pg_search_rows(pg_conn *c, const char *query, const char *kind, const char *scope)
{
	char like[256];
	size_t w = 0;
	const char *q = query != NULL ? query : "";
	const char *vals[3];
	pg_result *r;
	char *out;
	size_t cap;
	size_t len;
	int i;
	int n;
	for (; *q && w + 3 < sizeof like; q++) {
		if (*q == '%' || *q == '_' || *q == '\\')
			like[w++] = '\\';
		like[w++] = *q;
	}
	if (w + 2 < sizeof like)
		like[w++] = '%';
	like[w] = '\0';
	vals[0] = like;
	vals[1] = kind != NULL ? kind : "";
	vals[2] = scope != NULL ? scope : "";
	r = PQexecParams(c,
		"SELECT k, content FROM assistant_kv "
		"WHERE k LIKE $1 ESCAPE '\\' "
		"AND ($2 = '' OR kind = $2) "
		"AND ($3 = '' OR scope = $3) "
		"ORDER BY k LIMIT 50",
		3, NULL, vals, NULL, NULL, 0);
	if (r == NULL)
		return NULL;
	if (PQresultStatus(r) != PG_TUPLES_OK) {
		PQclear(r);
		return NULL;
	}
	n = PQntuples(r);
	cap = 64;
	for (i = 0; i < n; i++) {
		cap += strlen(PQgetvalue(r, i, 0)) + strlen(PQgetvalue(r, i, 1)) + 32;
	}
	if (cap > 1024 * 1024)
		cap = 1024 * 1024;
	out = malloc(cap);
	if (out == NULL) {
		PQclear(r);
		return NULL;
	}
	len = 0;
	len += (size_t)snprintf(out + len, cap - len, "[");
	for (i = 0; i < n && len + 8 < cap; i++) {
		char *ek = json_escape(PQgetvalue(r, i, 0));
		char *ec = json_escape(PQgetvalue(r, i, 1));
		if (ek == NULL || ec == NULL) {
			free(ek);
			free(ec);
			break;
		}
		len += (size_t)snprintf(out + len, cap - len,
			"%s{\"key\":\"%s\",\"content\":\"%s\"}",
			i ? "," : "", ek, ec);
		free(ek);
		free(ec);
	}
	if (len + 2 < cap)
		snprintf(out + len, cap - len, "]");
	PQclear(r);
	return out;
}

#endif
