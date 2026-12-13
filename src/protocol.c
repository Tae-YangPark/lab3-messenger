#include "protocol.h"
#include "net.h"
#include <string.h>

static gboolean identifier(const char *s)
{
    guint64 id;
    return g_ascii_string_to_unsigned(s, 10, 1, G_MAXUINT, &id, NULL);
}

static gboolean label(const char *s, size_t limit)
{
    if (!*s || strlen(s) > limit || !g_utf8_validate(s, -1, NULL))
        return FALSE;
    for (const char *p = s; *p; p = g_utf8_next_char(p)) {
        if (g_unichar_iscntrl(g_utf8_get_char(p)))
            return FALSE;
    }
    return TRUE;
}

static gboolean file_offer(char **v)
{
    guint64 size;
    if (!identifier(v[1]) || !label(v[2], 48))
        return FALSE;
    if (!g_ascii_string_to_unsigned(v[3], 10, 0, LIMIT, &size, NULL))
        return FALSE;
    const char *name = v[4];
    return label(name, 255) && !strpbrk(name, "/\\") && strcmp(name, ".") &&
           strcmp(name, "..");
}

static gboolean valid_chunk(const char *encoded)
{
    if (!*encoded || strlen(encoded) > 4096)
        return FALSE;
    gsize size;
    unsigned char *bytes = g_base64_decode(encoded, &size);
    char *canonical = g_base64_encode(bytes, size);
    gboolean valid = size > 0 && size <= CHUNK && !strcmp(encoded, canonical);
    g_free(canonical);
    g_free(bytes);
    return valid;
}

gboolean response_valid(char **v)
{
    guint n = g_strv_length(v);
    if (!n)
        return FALSE;
    const char *op = v[0];
    if (!strcmp(op, "ROOMS") || !strcmp(op, "USERS")) {
        if (n > 17)
            return FALSE;
        for (guint i = 1; i < n; i++) {
            if (!label(v[i], 48))
                return FALSE;
        }
        return TRUE;
    }
    if (!strcmp(op, "ROOM"))
        return n == 1 || (n == 2 && label(v[1], 48));
    if (!strcmp(op, "OK"))
        return n == 2 && label(v[1], 48);
    if (!strcmp(op, "ERROR") || !strcmp(op, "FAILED"))
        return n == 2 && label(v[1], 512);
    if (!strcmp(op, "MSG"))
        return n == 3 && label(v[1], 48) && label(v[2], 2048);
    if (!strcmp(op, "OFFER"))
        return n == 5 && file_offer(v);
    if (n < 2 || !identifier(v[1]))
        return FALSE;
    if (!strcmp(op, "NEXT") || !strcmp(op, "END") || !strcmp(op, "PENDING"))
        return n == 2;
    if (!strcmp(op, "DONE"))
        return n == 3 && label(v[2], 512);
    if (!strcmp(op, "DATA"))
        return n == 3 && valid_chunk(v[2]);
    return FALSE;
}
