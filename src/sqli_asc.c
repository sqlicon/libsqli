#define _GNU_SOURCE
#include "sqli_internal.h"

#include <string.h>
#include <stdio.h>

/* ----------------------------------------------------------------
 * ASC-BINARY body encoding for CONREQ (connection request)
 * Matches Client driver wire format exactly.
 *
 * Layout (inside tag 100):
 *   [2] tag 100: ASC-BINARY
 *   [2] tag 101: Version/Capability
 *     [4] protocol version (61)
 *     [2] float type len, [5] "IEEEM", [1] NUL
 *     [2] tag 108, [12] "sqlexec\0...\0"
 *     [2] version len, [N] "9.280\0"
 *     [2] RDS len, [N] "RDS#R000000\0"
 *     [2] app ID len, [N] "sqli\0"
 *     [4] Cap_1, [4] Cap_2, [4] Cap_3, [2] flags
 *     [2] user len, [N] user, [1] NUL
 *     [2] pass len, [N] pass, [1] NUL
 *     [8] proto "ol\0...\0", [4] proto ver, [8] transport
 *     [4] network level
 *     [2] tag 104, [2] options len, [4] options bitmask
 *     [2] server len, [N] server, [1] NUL
 *     [2] dbname (len+data+NUL or 0), [2] four zero shorts
 *     [2] tag 106, [2] env count, [per var]
 *     [2] tag 107, [4] reserved, [4] pid, [4] tid
 *     [2] hostname len, [N] hostname, [1] NUL
 *     [2] CWD len, [N] CWD, [1] NUL
 *     [2] tag 116, [2] block len, [4] res, [4] res, [2] len, [N] name, [1] NUL
 *     [2] tag 127: END
 */

/* Bounds-checked writers for ASC-BINARY encoding */
static bool w8_checked(uint8_t *buf, size_t buf_size, size_t *pos, uint8_t val)
{
    if (*pos >= buf_size)
        return false;
    buf[(*pos)++] = val;
    return true;
}

static bool w16_checked(uint8_t *buf, size_t buf_size, size_t *pos, uint16_t val)
{
    if (*pos > buf_size || buf_size - *pos < 2)
        return false;
    buf[*pos] = (uint8_t)((val >> 8) & 0xFF);
    buf[*pos + 1] = (uint8_t)(val & 0xFF);
    *pos += 2;
    return true;
}

static bool w32_checked(uint8_t *buf, size_t buf_size, size_t *pos, uint32_t val)
{
    if (*pos > buf_size || buf_size - *pos < 4)
        return false;
    buf[*pos] = (uint8_t)((val >> 24) & 0xFF);
    buf[*pos + 1] = (uint8_t)((val >> 16) & 0xFF);
    buf[*pos + 2] = (uint8_t)((val >> 8) & 0xFF);
    buf[*pos + 3] = (uint8_t)(val & 0xFF);
    *pos += 4;
    return true;
}

static bool wbytes_checked(uint8_t *buf, size_t buf_size, size_t *pos,
                           const void *src, size_t len)
{
    if (*pos > buf_size || buf_size - *pos < len)
        return false;
    if (len > 0)
        memcpy(buf + *pos, src, len);
    *pos += len;
    return true;
}

/* Write a length-prefixed NUL-terminated string: [len+1 (2B BE)][bytes][NUL].
 * Both the length prefix and payload use the exact same bounded length. */
static bool wstr_z_checked(uint8_t *buf, size_t buf_size, size_t *pos, const char *s)
{
    if (s == NULL)
        s = "";
    size_t len = strnlen(s, 0xFFFEu);
    if (!w16_checked(buf, buf_size, pos, (uint16_t)(len + 1)))
        return false;
    if (!wbytes_checked(buf, buf_size, pos, s, len))
        return false;
    return w8_checked(buf, buf_size, pos, 0);
}

static void sqli_get_ipc_app_path(char *buf, size_t buf_size)
{
    if (buf == NULL || buf_size == 0)
        return;

    const char *env_path = getenv("SQLI_IPC_APP_PATH");
    if (env_path && env_path[0] != '\0') {
        snprintf(buf, buf_size, "%s", env_path);
        return;
    }

#ifdef _WIN32
    if (GetModuleFileNameA(NULL, buf, (DWORD)buf_size) == 0 ||
        buf[0] == '\0') {
        snprintf(buf, buf_size, "sqlicon.exe");
    }
#else
    snprintf(buf, buf_size, "%s", "/usr/lib/informix/current/bin/dbaccess");
    if (access(buf, X_OK) != 0) {
        ssize_t link_len = readlink("/proc/self/exe", buf, buf_size - 1);
        if (link_len > 0) {
            buf[link_len] = '\0';
        } else {
            snprintf(buf, buf_size, "sqlicon");
        }
    } else {
        char resolved[512];
        if (realpath(buf, resolved) != NULL) {
            snprintf(buf, buf_size, "%s", resolved);
        }
    }
#endif
}

/* ----------------------------------------------------------------
 * sqli_asc_encode_conreq
 * ---------------------------------------------------------------- */

size_t sqli_asc_encode_conreq(sqli_conn_t *c, uint8_t *buf, size_t buf_size,
                              const char *transport)
{
    if (c == NULL || buf == NULL || buf_size < 64)
        return 0;

    size_t p = 0;

    /* Tag 100: ASC-BINARY wrapper */
    if (!w16_checked(buf, buf_size, &p, SQLI_TAG_ASC_BINARY)) return 0;

    /* Tag 101: Version/Capability block */
    if (!w16_checked(buf, buf_size, &p, SQLI_TAG_VERSION_CAPS)) return 0;

    /* Protocol version */
    if (!w32_checked(buf, buf_size, &p, SQLI_PROTO_VERSION)) return 0;

    /* Float type: length(2) + "IEEEM"(5) + NUL(1) = 8 */
    if (!wstr_z_checked(buf, buf_size, &p, "IEEEM")) return 0;

    /* Tag 108: Product type — 12 bytes: "sqlexec" + 5 NULs (matches Client/server format) */
    if (!w16_checked(buf, buf_size, &p, SQLI_TAG_PRODUCT_TYPE)) return 0;
    const char product_type[12] = {'s','q','l','e','x','e','c',0,0,0,0,0};
    if (!wbytes_checked(buf, buf_size, &p, product_type, 12)) return 0;

    /* Product version: "9.280" + NUL */
    if (!wstr_z_checked(buf, buf_size, &p, "9.280")) return 0;

    /* RDS number: "RDS#R000000" + NUL — no tag, matches Client */
    if (!wstr_z_checked(buf, buf_size, &p, "RDS#R000000")) return 0;

    /* App ID: "sqli" + NUL */
    if (!wstr_z_checked(buf, buf_size, &p, "sqli")) return 0;

    /* Capabilities */
    if (!w32_checked(buf, buf_size, &p, SQLI_CLIENT_CAP_1)) return 0;  /* Cap_1 */
    if (!w32_checked(buf, buf_size, &p, 0)) return 0;                  /* Cap_2 */
    if (!w32_checked(buf, buf_size, &p, 0)) return 0;                  /* Cap_3 */
    if (!w16_checked(buf, buf_size, &p, 1)) return 0;                  /* flags = 1 */

    /* Username — len(2) + data + NUL */
    if (!wstr_z_checked(buf, buf_size, &p, c->username)) return 0;

    /* Password — len(2) + data + NUL */
    if (!wstr_z_checked(buf, buf_size, &p, c->password)) return 0;

    /* Protocol name: 8 bytes, no length prefix: "ol" + 6 NULs (matches Client) */
    {
        uint8_t proto_name[8] = {0};
        memcpy(proto_name, "ol", 2);
        if (!wbytes_checked(buf, buf_size, &p, proto_name, 8)) return 0;
    }

    /* Protocol version: 4-byte BE integer = 61 */
    if (!w32_checked(buf, buf_size, &p, SQLI_PROTO_VERSION)) return 0;

    /* Transport: fixed 8 bytes, no length prefix: "tlitcp"/"ipcstr" + NULs */
    {
        uint8_t transport_name[8] = {0};
        if (transport != NULL) {
            size_t tlen = strnlen(transport, 7);
            memcpy(transport_name, transport, tlen);
        } else {
            memcpy(transport_name, "tlitcp", 6);
        }
        if (!wbytes_checked(buf, buf_size, &p, transport_name, 8)) return 0;
    }

    /* Network level: 4-byte int (matches Client driver) */
    if (!w32_checked(buf, buf_size, &p, 1)) return 0;

    /* Tag 104: Statement options — type=11, stmtoptions=3 (ASF_AMBIG_SEOL) */
    if (!w16_checked(buf, buf_size, &p, SQLI_TAG_STMT_OPTIONS)) return 0;
    if (!w16_checked(buf, buf_size, &p, 11)) return 0;
    if (!w32_checked(buf, buf_size, &p, 3u)) return 0;

    /* Servername — len(2) + data + NUL */
    if (!wstr_z_checked(buf, buf_size, &p, c->server)) return 0;

    /* Database name — Client sends empty (opened via SQ_DBOPEN later) */
    if (!w16_checked(buf, buf_size, &p, 0)) return 0;

    /* Reserved: four shorts = 0 */
    if (!w16_checked(buf, buf_size, &p, 0)) return 0;
    if (!w16_checked(buf, buf_size, &p, 0)) return 0;
    if (!w16_checked(buf, buf_size, &p, 0)) return 0;
    if (!w16_checked(buf, buf_size, &p, 0)) return 0;

    /* Tag 106: Environment variables — match Client env vars */
    if (!w16_checked(buf, buf_size, &p, SQLI_TAG_ENV_VARS)) return 0;
    size_t env_start = p;
    if (!w16_checked(buf, buf_size, &p, 0)) return 0; /* placeholder for count */

    /* Helper: write one env var (name + value), return count added */
    typedef struct { const char *name; const char *value; } env_pair;
    env_pair env_pairs[] = {
        {"DBPATH", "."},
        {"CLIENT_LOCALE", c->client_locale && c->client_locale[0] ? c->client_locale : "en_US.utf8"},
        {"CLNT_PAM_CAPABLE", "1"},
        {"IFX_UPDDESC", "1"},
        {"DB_LOCALE", c->db_locale && c->db_locale[0] ? c->db_locale : "en_US.8859-1"},
        {"NODEFDAC", "no"},
    };
    size_t num_env = sizeof(env_pairs) / sizeof(env_pairs[0]);
    size_t env_count = 0;
    for (size_t k = 0; k < num_env; k++) {
        size_t name_len = strnlen(env_pairs[k].name, 0xFFFEu);
        size_t val_len = strnlen(env_pairs[k].value, 0xFFFEu);
        size_t entry_len = 2 + name_len + 1 + 2 + val_len + 1;
        if (entry_len < buf_size - p) {
            if (!wstr_z_checked(buf, buf_size, &p, env_pairs[k].name)) return 0;
            if (!wstr_z_checked(buf, buf_size, &p, env_pairs[k].value)) return 0;
            env_count++;
        }
    }

    buf[env_start] = (uint8_t)(env_count >> 8);
    buf[env_start + 1] = (uint8_t)(env_count & 0xFF);

    /* Tag 107: Environment info */
    if (!w16_checked(buf, buf_size, &p, SQLI_TAG_ENV_INFO)) return 0;
    if (!w32_checked(buf, buf_size, &p, 0)) return 0;  /* reserved */

    /* Process ID */
    if (!w32_checked(buf, buf_size, &p, (uint32_t)getpid())) return 0;

    /* Thread ID (use 0 as placeholder for real thread ID) */
    if (!w32_checked(buf, buf_size, &p, 0)) return 0;

    /* Hostname — len(2) + data + NUL */
    char hostname[256];
    hostname[0] = '\0';
    if (gethostname(hostname, sizeof(hostname) - 1) != 0)
        snprintf(hostname, sizeof(hostname), "localhost");
    hostname[sizeof(hostname) - 1] = '\0';
    if (!wstr_z_checked(buf, buf_size, &p, hostname)) return 0;

    /* 2-byte reserved (matches Client encodeEnvPInfo) */
    if (!w16_checked(buf, buf_size, &p, 0)) return 0;

    /* CWD — len(2) + data + NUL */
    char cwd[512];
    cwd[0] = '\0';
    if (getcwd(cwd, sizeof(cwd) - 1) == NULL)
        snprintf(cwd, sizeof(cwd), ".");
    cwd[sizeof(cwd) - 1] = '\0';
    if (!wstr_z_checked(buf, buf_size, &p, cwd)) return 0;

    /* Tag 116: App name block — len(2) + data + NUL */
    const char *app_name = "libsqli";
    size_t app_len = strlen(app_name);
    if (!w16_checked(buf, buf_size, &p, SQLI_TAG_APP_NAME)) return 0;
    if (!w16_checked(buf, buf_size, &p, (uint16_t)(10 + app_len + 1))) return 0;
    if (!w32_checked(buf, buf_size, &p, 0)) return 0;
    if (!w32_checked(buf, buf_size, &p, 0)) return 0;
    if (!wstr_z_checked(buf, buf_size, &p, app_name)) return 0;

    /* Tag 127: End marker */
    if (!w16_checked(buf, buf_size, &p, SQLI_TAG_END)) return 0;

    return p;
}

/* ----------------------------------------------------------------
 * Base64 encoding (for onipcstr IPC preamble)
 * ---------------------------------------------------------------- */

/* Informix's onipcstr preamble uses a non-standard Base64 alphabet:
 * '.' in place of '+' and '_' in place of '/'. Verified against a real
 * dbaccess client trace (strace -e trace=network on the sendto() call
 * building this preamble) — the server rejects the connection outright
 * if the standard '+'/'/' characters appear in the encoded body. */
static const char sqli_b64_alpha[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._";

static size_t sqli_b64_encode(const uint8_t *src, size_t src_len,
                              char *dst, size_t dst_size)
{
    size_t out = 0;
    size_t i = 0;

    while (i + 2 < src_len) {
        if (out + 4 >= dst_size) return 0;
        dst[out++] = sqli_b64_alpha[src[i] >> 2];
        dst[out++] = sqli_b64_alpha[((src[i] & 0x03) << 4) | (src[i + 1] >> 4)];
        dst[out++] = sqli_b64_alpha[((src[i + 1] & 0x0F) << 2) | (src[i + 2] >> 6)];
        dst[out++] = sqli_b64_alpha[src[i + 2] & 0x3F];
        i += 3;
    }

    if (i < src_len) {
        if (out + 3 >= dst_size) return 0;
        dst[out++] = sqli_b64_alpha[src[i] >> 2];
        if (i + 1 < src_len) {
            dst[out++] = sqli_b64_alpha[((src[i] & 0x03) << 4) | (src[i + 1] >> 4)];
            dst[out++] = sqli_b64_alpha[(src[i + 1] & 0x0F) << 2];
        } else {
            dst[out++] = sqli_b64_alpha[(src[i] & 0x03) << 4];
        }
    }

    return out;
}

/* ----------------------------------------------------------------
 * sqli_asc_encode_ipc_preamble
 *
 * Build the "sqAZ" connection request for onipcstr (Unix socket).
 *
 * Format: "sqAZQBPQAA" + text_header + ":" + base64(binary_body) + "\0"
 *
 * The text header contains product info and environment variables.
 * The binary body contains connection parameters in a fixed layout.
 * Layout verified byte-for-byte against dbaccess 14.10.12.5 trace.
 * ---------------------------------------------------------------- */

size_t sqli_asc_encode_ipc_preamble(sqli_conn_t *c, uint8_t *buf, size_t buf_size,
                                    const char *transport)
{
    (void)transport; /* Always "ipcstr" for Unix socket connections */
    if (c == NULL || buf == NULL || buf_size < 512)
        return 0;

    const char *dl = c->db_locale && c->db_locale[0]
                     ? c->db_locale : "en_US.utf8";
    size_t p = 10; /* Leave 10 bytes for the dynamically generated magic header */
    bool legacy_style = !(c->username != NULL && strcmp(c->username, "informix") == 0);

    /* Product string: "sqlexec <user> <ver> serial -p -fIEEEI " */
    const char *user = c->username;
    if (user == NULL) user = "";
    const char *version = "9.240";

    {
        int n = (int)snprintf((char *)buf + p, buf_size - p,
                              legacy_style
                                  ? "sqlexec %-6s %s serial -p -fIEEEI "
                                  : "sqlexec %-9s %s serial -p -fIEEEI ",
                              user, version);
        if (n < 0 || (size_t)n >= buf_size - p) return 0;
        p += (size_t)n;
    }

    /* Environment variables with trailing space before colon.
     * Verified against two real dbaccess traces (14.10.12.5 and
     * 14.10.13.10, both with username "informix", i.e. legacy_style
     * false): neither sends DBDATE=/DBMONEY=/INFORMIXCONTIME=/DB_LOCALE=
     * here, and CLIENT_LOCALE is set to the effective locale (matching
     * db_locale when client_locale wasn't explicitly configured), not a
     * hardcoded "en_US.utf8" default. */
    {
        const char *srv = c->server;
        if (srv == NULL) srv = "";
        const char *client_locale_out = (c->client_locale && c->client_locale[0])
                                        ? c->client_locale : dl;

        int n;
        if (legacy_style) {
            n = (int)snprintf((char *)buf + p, buf_size - p,
                              "DBPATH=//%s CLIENT_LOCALE=%s NODEFDAC=no "
                              "CLNT_PAM_CAPABLE=1 DB_LOCALE=%s ",
                              srv, client_locale_out, dl);
        } else {
            n = (int)snprintf((char *)buf + p, buf_size - p,
                              "DBPATH=//%s CLIENT_LOCALE=%s NODEFDAC=no "
                              "CLNT_PAM_CAPABLE=1 ",
                              srv, client_locale_out);
        }
        if (n < 0 || (size_t)n >= buf_size - p) return 0;
        p += (size_t)n;
    }

    /* Separator */
    buf[p++] = ':';

    /* --- Binary body (before base64) --- */
    /* Layout from dbaccess trace - 191 bytes for reference server.
     * Fixed prefix (66 bytes) + variable fields. */
    uint8_t body[512];
    size_t bp = 0;

    #define wb16(v) do { \
        uint16_t wb16_value__ = (uint16_t)(v); \
        if (bp + 2 >= sizeof(body)) goto ipc_fail; \
        body[bp++] = (uint8_t)(wb16_value__ >> 8); \
        body[bp++] = (uint8_t)(wb16_value__); \
    } while (0)

    const char *srv = c->server;
    if (srv == NULL) srv = "";

    /* === Fixed prefix (66 bytes) === */

    /* Server identifier (16 bytes): "on" at offset 6, left-aligned */
    wb16(0x006D); wb16(0x0000); wb16(0x003D);
    if (bp + 10 >= sizeof(body)) goto ipc_fail;
    body[bp++] = 'o'; body[bp++] = 'n';
    memset(body + bp, 0, 8); bp += 8;

    /* Transport (16 bytes): tag + "ipcstr" + pad + value */
    wb16(0x003D);
    if (bp + 14 >= sizeof(body)) goto ipc_fail;
    memcpy(body + bp, "ipcstr", 6); bp += 6;
    memset(body + bp, 0, 4); bp += 4;
    wb16(0x0001); wb16(0x0000);

    /* Version (6 bytes) */
    wb16(0x013C); wb16(0x0000); wb16(0x0000);

    /* Product (16 bytes): 4*NUL + "sqlexec" + 5*NUL */
    if (bp + 16 >= sizeof(body)) goto ipc_fail;
    memset(body + bp, 0, 4); bp += 4;
    memcpy(body + bp, "sqlexec", 7); bp += 7;
    memset(body + bp, 0, 5); bp += 5;

    /* App ID (5 bytes): len(2)=5 + "sqli" + NUL */
    wb16(0x0005);
    if (bp + 4 >= sizeof(body)) goto ipc_fail;
    memcpy(body + bp, "sqli", 4); bp += 4;
    body[bp++] = 0;

    /* Capabilities (6 bytes) */
    wb16(0x0006); wb16(0x0000); wb16(0x0003);

    /* === Variable fields === */

    /* Server name: len(2) + name + NUL (len includes NUL) */
    {
        size_t sl = strlen(srv);
        wb16((uint16_t)(sl + 1));
        if (bp + sl >= sizeof(body)) goto ipc_fail;
        memcpy(body + bp, srv, sl); bp += sl;
        body[bp++] = 0;
    }

    /* Per dbaccess trace: tag 0x006b + zero/pid/zero words. */
    wb16(0x006B);
    if (bp + 12 >= sizeof(body)) goto ipc_fail;
    memset(body + bp, 0, 4); bp += 4;
    uint32_t pid_val = (uint32_t)getpid();
    body[bp++] = (uint8_t)(pid_val >> 24);
    body[bp++] = (uint8_t)(pid_val >> 16);
    body[bp++] = (uint8_t)(pid_val >> 8);
    body[bp++] = (uint8_t)pid_val;
    memset(body + bp, 0, 4); bp += 4;

    /* Hostname: len(2) + name + NUL + two trailing NUL bytes observed in dbaccess.
     * len includes the NUL terminator (matches the server-name field convention
     * below). Must reflect the actual hostname length, not a fixed reference
     * value — a stale hardcoded length desyncs every field the server reads
     * after it, causing the server to silently drop the connection. */
    {
        char hostname[256];
        hostname[0] = '\0';
        gethostname(hostname, sizeof(hostname) - 1);
        size_t hlen = strlen(hostname);
        wb16((uint16_t)(hlen + 1));
        if (bp + hlen + 3 >= sizeof(body)) goto ipc_fail;
        memcpy(body + bp, hostname, hlen); bp += hlen;
        body[bp++] = 0;
        body[bp++] = 0;
        body[bp++] = 0;
    }

    /* CWD: len(2) + path + NUL (len includes NUL).
     * Verified against two real dbaccess traces (14.10.12.5 and
     * 14.10.13.10, both run as the "informix" user, i.e. legacy_style
     * false): both encoded the process's actual getcwd() output (e.g.
     * "/home/admin", "/"), not pw_dir ("/var/lib/informix" in both
     * cases) — the legacy/modern split here was not observed in either
     * real trace, so getcwd() is used unconditionally. */
    {
        char cwd[512];
        cwd[0] = '\0';
        if (getcwd(cwd, sizeof(cwd) - 1) == NULL) {
            snprintf(cwd, sizeof(cwd), ".");
        }
        size_t cwd_len = strlen(cwd);
        wb16((uint16_t)(cwd_len + 1));
        if (bp + cwd_len >= sizeof(body)) goto ipc_fail;
        memcpy(body + bp, cwd, cwd_len); bp += cwd_len;
        body[bp++] = 0;
    }

    /* dbaccess sends constant value 2 in tag 0x006e. */
    wb16(0x006E); wb16(0x0004);
    if (bp + 4 >= sizeof(body)) goto ipc_fail;
    body[bp++] = 0;
    body[bp++] = 0;
    body[bp++] = 0;
    body[bp++] = 2;

    /* Tag 0x0074: container tag wrapping TID/tag info and client app path.
     * Length of the block is 10 + strlen(app_path) + 1:
     * 4 bytes (ldlong) + 4 bytes (ldlong) + 2 bytes (app_path_len) + (app_path + NUL).
     * Server uses this length to skip past the app path to the 0x007F end marker.
     * Hardcoding this length desynchronizes tag parsing for any executable path
     * of different length, causing server rejection with error -408. */
    {
        char app_path_buf[512];
        app_path_buf[0] = '\0';
        sqli_get_ipc_app_path(app_path_buf, sizeof(app_path_buf));
        size_t al = strlen(app_path_buf);
        size_t tag74_len = 4 + 4 + 2 + al + 1;

        wb16(0x0074);
        wb16((uint16_t)tag74_len);
        wb16(0x0000);
        wb16(legacy_style ? 0x03E8 : 0x03E7);

        if (bp + 4 >= sizeof(body)) goto ipc_fail;
        body[bp++] = 0; body[bp++] = 0;
        if (legacy_style) {
            body[bp++] = 0x03;
            body[bp++] = 0xE8;
        } else {
            body[bp++] = 3;
            body[bp++] = 0xDD;
        }

        wb16((uint16_t)(al + 1));
        if (bp + al + 1 >= sizeof(body)) goto ipc_fail;
        memcpy(body + bp, app_path_buf, al); bp += al;
        body[bp++] = 0;
    }

    /* End marker */
    wb16(0x007F);

    #undef wb16

    /* Base64-encode the binary body into the main buffer */
    {
        size_t b64_len = sqli_b64_encode(body, bp, (char *)buf + p, buf_size - p);
        if (b64_len == 0) return 0;
        p += b64_len;
    }

    /* NUL terminator */
    if (p + 1 >= buf_size) return 0;
    buf[p++] = 0;

    /* Generate the magic header dynamically based on the actual length */
    {
        size_t rest_len = p - 4; /* Preamble length minus the 4-byte prefix */
        uint8_t header[6];
        header[0] = (uint8_t)((rest_len >> 8) & 0xFF);
        header[1] = (uint8_t)(rest_len & 0xFF);
        header[2] = 0x01;
        header[3] = 0x3D;
        header[4] = 0x00;
        header[5] = 0x00;

        buf[0] = 's';
        buf[1] = 'q';
        size_t h_len = sqli_b64_encode(header, 6, (char *)buf + 2, 9);
        if (h_len != 8) return 0;
    }

    return p;

ipc_fail:
    return 0;
}
