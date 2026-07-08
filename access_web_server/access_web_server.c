/*
 * access_web_server.c - Web dashboard for face access control
 *
 * Modes:
 *   GET /  or  GET /?mode=log    -> Attendance Log (auto-refresh 2s)
 *   GET /?mode=users             -> User Management
 *   GET /rename?internal_id=...&display_name=... -> Rename user
 *
 * Log file:     /sharefs/access_log.csv
 * Enroll file:  /sharefs/face_recognize_vote/enroll_name.txt
 *
 * Build: riscv64-unknown-linux-gnu-gcc -O2 -Wall access_web_server.c -o access_web_server
 * Run:   ./access_web_server [port]
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <errno.h>

#define LOG_FILE     "/sharefs/access_log.csv"
#define ENROLL_FILE  "/sharefs/face_recognize_vote/enroll_name.txt"
#define ENROLL_TMP   "/sharefs/face_recognize_vote/enroll_name.tmp"
#define ENROLL_BAK   "/sharefs/face_recognize_vote/enroll_name.bak"

#define MAX_LINE     512
#define MAX_ROWS     2048
#define BUF_SIZE     65536

/* ============================================================
 * URL decode
 * ============================================================ */
static void url_decode(const char *src, char *dst, size_t dst_size)
{
    size_t i = 0, j = 0;
    while (src[i] && j < dst_size - 1) {
        if (src[i] == '%' && src[i+1] && src[i+2]) {
            char hex[3] = {src[i+1], src[i+2], 0};
            dst[j++] = (char)strtol(hex, NULL, 16);
            i += 3;
        } else if (src[i] == '+') {
            dst[j++] = ' ';
            i++;
        } else {
            dst[j++] = src[i++];
        }
    }
    dst[j] = '\0';
}

/* ============================================================
 * Extract query parameter value by name
 * ============================================================ */
static void get_query_param(const char *query, const char *name, char *out, size_t out_size)
{
    out[0] = '\0';
    if (!query) return;

    char buf[MAX_LINE];
    strncpy(buf, query, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    char *saveptr = NULL;
    char *token = strtok_r(buf, "&", &saveptr);
    while (token) {
        char *eq = strchr(token, '=');
        if (eq) {
            *eq = '\0';
            if (strcmp(token, name) == 0) {
                url_decode(eq + 1, out, out_size);
                return;
            }
        }
        token = strtok_r(NULL, "&", &saveptr);
    }
}

/* ============================================================
 * Format time with +8 hours
 * ============================================================ */
static void format_time_plus8(const char *raw, char *out, size_t out_size)
{
    if (!raw || !raw[0]) {
        snprintf(out, out_size, "-");
        return;
    }

    time_t t = 0;
    struct tm tm_buf;

    /* Try YYYY-MM-DD HH:MM:SS */
    if (strlen(raw) >= 19 && raw[4] == '-' && raw[7] == '-') {
        memset(&tm_buf, 0, sizeof(tm_buf));
        if (sscanf(raw, "%d-%d-%d %d:%d:%d",
                   &tm_buf.tm_year, &tm_buf.tm_mon, &tm_buf.tm_mday,
                   &tm_buf.tm_hour, &tm_buf.tm_min, &tm_buf.tm_sec) == 6) {
            tm_buf.tm_year -= 1900;
            tm_buf.tm_mon -= 1;
            tm_buf.tm_isdst = -1;
            t = mktime(&tm_buf);
            if (t != (time_t)-1) {
                t += 8 * 3600;
                struct tm *lt = localtime(&t);
                if (lt) {
                    strftime(out, out_size, "%Y-%m-%d %H:%M:%S", lt);
                    return;
                }
            }
        }
    }

    /* Try pure epoch seconds */
    char *endptr = NULL;
    long val = strtol(raw, &endptr, 10);
    if (endptr != raw && (*endptr == '\0' || *endptr == ',' || *endptr == ' ')) {
        t = (time_t)val + 8 * 3600;
        struct tm *lt = localtime(&t);
        if (lt) {
            strftime(out, out_size, "%Y-%m-%d %H:%M:%S", lt);
            return;
        }
    }

    /* Fallback: raw */
    snprintf(out, out_size, "%s", raw);
}

/* ============================================================
 * Get CSS class for status/action
 * ============================================================ */
static const char *status_class(const char *action)
{
    if (strstr(action, "OPEN_DOOR") || strstr(action, "GRANTED")) return "open";
    if (strstr(action, "ALARM")) return "alarm";
    if (strstr(action, "UNKNOWN")) return "unknown";
    if (strstr(action, "ENROLL")) return "enroll";
    return "";
}

/* ============================================================
 * Send HTTP response helper
 * ============================================================ */
static void send_response(int fd, int code, const char *content_type, const char *body)
{
    char header[512];
    const char *status_text;
    switch (code) {
        case 200: status_text = "OK"; break;
        case 302: status_text = "Found"; break;
        case 400: status_text = "Bad Request"; break;
        case 500: status_text = "Internal Server Error"; break;
        default:  status_text = "OK"; break;
    }
    int hlen = snprintf(header, sizeof(header),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Connection: close\r\n"
        "Content-Length: %zu\r\n"
        "\r\n",
        code, status_text, content_type, strlen(body));
    send(fd, header, hlen, 0);
    if (body && body[0])
        send(fd, body, strlen(body), 0);
}

/* ============================================================
 * Send redirect
 * ============================================================ */
static void send_redirect(int fd, const char *location)
{
    char resp[512];
    int len = snprintf(resp, sizeof(resp),
        "HTTP/1.1 302 Found\r\n"
        "Location: %s\r\n"
        "Connection: close\r\n"
        "Content-Length: 0\r\n"
        "\r\n", location);
    send(fd, resp, len, 0);
}

/* ============================================================
 * HTML header
 * ============================================================ */
static void html_header(char *buf, size_t buf_size, const char *mode)
{
    snprintf(buf, buf_size,
        "<!DOCTYPE html><html><head><meta charset='utf-8'>"
        "%s"
        "<title>Face Access Control Dashboard</title>"
        "<style>"
        "body{font-family:Arial,'Microsoft YaHei',sans-serif;margin:20px;background:#f3f3f3;}"
        "h1{margin-bottom:10px;color:#333;}"
        ".nav{margin-bottom:20px;}"
        ".nav a{display:inline-block;padding:8px 16px;margin-right:5px;text-decoration:none;"
        "     background:#ddd;color:#333;border-radius:4px;}"
        ".nav a.active{background:#2196F3;color:white;font-weight:bold;}"
        ".card{background:white;padding:20px;border-radius:6px;box-shadow:0 1px 3px rgba(0,0,0,0.1);}"
        "table{border-collapse:collapse;width:100%%;}"
        "th,td{border:1px solid #ddd;padding:8px;text-align:center;}"
        "th{background:#333;color:white;}"
        "tr:nth-child(even){background:#f9f9f9;}"
        ".open{color:#27ae60;font-weight:bold;}"
        ".alarm{color:#e74c3c;font-weight:bold;}"
        ".unknown{color:#d35400;font-weight:bold;}"
        ".enroll{color:#2980b9;font-weight:bold;}"
        "input[type=text]{padding:4px 8px;border:1px solid #ccc;border-radius:3px;}"
        "button{padding:5px 12px;background:#2196F3;color:white;border:none;border-radius:3px;cursor:pointer;}"
        "button:hover{background:#1976D2;}"
        "</style></head><body>",
        strcmp(mode, "log") == 0 ? "<meta http-equiv='refresh' content='2'>" : "");
}

static void html_footer(char *buf, size_t buf_size)
{
    snprintf(buf, buf_size, "</body></html>");
}

/* ============================================================
 * Handle /rename
 * ============================================================ */
static void handle_rename(int fd, const char *query)
{
    char internal_id[MAX_LINE] = {0};
    char display_name[MAX_LINE] = {0};

    get_query_param(query, "internal_id", internal_id, sizeof(internal_id));
    get_query_param(query, "display_name", display_name, sizeof(display_name));

    /* Validate */
    if (strncmp(internal_id, "user-", 5) != 0) {
        send_redirect(fd, "/?mode=users");
        return;
    }
    if (display_name[0] == '\0') {
        send_redirect(fd, "/?mode=users");
        return;
    }
    /* Check for forbidden chars in display_name */
    if (strchr(display_name, ',') || strchr(display_name, '\n') || strchr(display_name, '\r')) {
        send_redirect(fd, "/?mode=users");
        return;
    }

    /* Read existing file */
    FILE *fp = fopen(ENROLL_FILE, "r");
    char lines[MAX_ROWS][MAX_LINE];
    int line_count = 0;
    int found = 0;

    if (fp) {
        char line[MAX_LINE];
        while (fgets(line, sizeof(line), fp) && line_count < MAX_ROWS) {
            /* Remove trailing newline */
            size_t len = strlen(line);
            while (len > 0 && (line[len-1] == '\n' || line[len-1] == '\r'))
                line[--len] = '\0';
            if (len == 0) continue;

            char *comma = strchr(line, ',');
            if (comma) {
                *comma = '\0';
                char *key = line;
                char *val = comma + 1;
                if (strcmp(key, internal_id) == 0) {
                    found = 1;
                    /* Update */
                    snprintf(lines[line_count], sizeof(lines[0]), "%s,%s", internal_id, display_name);
                } else {
                    snprintf(lines[line_count], sizeof(lines[0]), "%s,%s", key, val);
                }
            } else {
                snprintf(lines[line_count], sizeof(lines[0]), "%s", line);
            }
            line_count++;
        }
        fclose(fp);
    }

    if (!found) {
        /* Append new entry */
        if (line_count < MAX_ROWS) {
            snprintf(lines[line_count], sizeof(lines[0]), "%s,%s", internal_id, display_name);
            line_count++;
        }
    }

    /* Safe write: tmp -> bak -> rename */
    FILE *tmp = fopen(ENROLL_TMP, "w");
    if (!tmp) {
        send_redirect(fd, "/?mode=users");
        return;
    }
    for (int i = 0; i < line_count; i++) {
        fprintf(tmp, "%s\n", lines[i]);
    }
    fclose(tmp);

    /* Backup old */
    rename(ENROLL_FILE, ENROLL_BAK);
    /* Move tmp to real */
    rename(ENROLL_TMP, ENROLL_FILE);

    send_redirect(fd, "/?mode=users");
}

/* ============================================================
 * Handle mode=log
 * ============================================================ */
static void handle_log(int fd)
{
    char buf[BUF_SIZE];
    char line[MAX_LINE];
    char time_buf[64];
    int offset = 0;

    offset += snprintf(buf + offset, sizeof(buf) - offset, "<html><head><meta charset='utf-8'>");
    offset += snprintf(buf + offset, sizeof(buf) - offset, "<meta http-equiv='refresh' content='2'>");
    offset += snprintf(buf + offset, sizeof(buf) - offset,
        "<title>人脸门禁控制面板</title>"
        "<style>"
        "body{font-family:Arial,'Microsoft YaHei',sans-serif;margin:20px;background:#f3f3f3;}"
        "h1{margin-bottom:10px;color:#333;}"
        ".nav{margin-bottom:20px;}"
        ".nav a{display:inline-block;padding:8px 16px;margin-right:5px;text-decoration:none;"
        "     background:#ddd;color:#333;border-radius:4px;}"
        ".nav a.active{background:#2196F3;color:white;font-weight:bold;}"
        ".card{background:white;padding:20px;border-radius:6px;box-shadow:0 1px 3px rgba(0,0,0,0.1);}"
        "table{border-collapse:collapse;width:100%%;}"
        "th,td{border:1px solid #ddd;padding:8px;text-align:center;}"
        "th{background:#333;color:white;}"
        "tr:nth-child(even){background:#f9f9f9;}"
        ".open{color:#27ae60;font-weight:bold;}"
        ".alarm{color:#e74c3c;font-weight:bold;}"
        ".unknown{color:#d35400;font-weight:bold;}"
        ".enroll{color:#2980b9;font-weight:bold;}"
        "</style></head><body>");

    offset += snprintf(buf + offset, sizeof(buf) - offset,
        "<h1>人脸门禁控制面板</h1>"
        "<div class='nav'>"
        "<a href='/?mode=log' class='active'>考勤记录</a>"
        "<a href='/?mode=users'>人员管理</a>"
        "</div>"
        "<div class='card'><table>"
        "<tr><th>时间</th><th>姓名</th><th>状态</th><th>操作</th><th>分数</th></tr>");

    FILE *fp = fopen(LOG_FILE, "r");
    if (fp) {
        /* Skip header line */
        fgets(line, sizeof(line), fp);
        while (fgets(line, sizeof(line), fp)) {
            size_t len = strlen(line);
            while (len > 0 && (line[len-1] == '\n' || line[len-1] == '\r'))
                line[--len] = '\0';
            if (len == 0) continue;

            /* Parse CSV: time,name,status,action,score */
            char timestr[MAX_LINE] = {0};
            char name[MAX_LINE] = {0};
            char status[MAX_LINE] = {0};
            char action[MAX_LINE] = {0};
            char score[MAX_LINE] = {0};

            char *saveptr = NULL;
            char *tok = strtok_r(line, ",", &saveptr);
            if (tok) { strncpy(timestr, tok, sizeof(timestr)-1); }
            tok = strtok_r(NULL, ",", &saveptr);
            if (tok) { strncpy(name, tok, sizeof(name)-1); }
            tok = strtok_r(NULL, ",", &saveptr);
            if (tok) { strncpy(status, tok, sizeof(status)-1); }
            tok = strtok_r(NULL, ",", &saveptr);
            if (tok) { strncpy(action, tok, sizeof(action)-1); }
            tok = strtok_r(NULL, ",", &saveptr);
            if (tok) { strncpy(score, tok, sizeof(score)-1); }

            format_time_plus8(timestr, time_buf, sizeof(time_buf));

            const char *cls = status_class(action);

            offset += snprintf(buf + offset, sizeof(buf) - offset,
                "<tr><td>%s</td><td>%s</td><td>%s</td>"
                "<td class='%s'>%s</td><td>%s</td></tr>",
                time_buf, name, status, cls, action, score);
        }
        fclose(fp);
    } else {
        offset += snprintf(buf + offset, sizeof(buf) - offset,
            "<tr><td colspan='5'>无法打开CSV文件: %s</td></tr>", LOG_FILE);
    }

    offset += snprintf(buf + offset, sizeof(buf) - offset,
        "</table></div></body></html>");

    send_response(fd, 200, "text/html; charset=utf-8", buf);
}

/* ============================================================
 * Handle mode=users
 * ============================================================ */
static void handle_users(int fd)
{
    char buf[BUF_SIZE];
    char line[MAX_LINE];
    int offset = 0;

    offset += snprintf(buf + offset, sizeof(buf) - offset,
        "<!DOCTYPE html><html><head><meta charset='utf-8'>"
        "<title>人脸门禁控制面板</title>"
        "<style>"
        "body{font-family:Arial,'Microsoft YaHei',sans-serif;margin:20px;background:#f3f3f3;}"
        "h1{margin-bottom:10px;color:#333;}"
        ".nav{margin-bottom:20px;}"
        ".nav a{display:inline-block;padding:8px 16px;margin-right:5px;text-decoration:none;"
        "     background:#ddd;color:#333;border-radius:4px;}"
        ".nav a.active{background:#2196F3;color:white;font-weight:bold;}"
        ".card{background:white;padding:20px;border-radius:6px;box-shadow:0 1px 3px rgba(0,0,0,0.1);}"
        "table{border-collapse:collapse;width:100%%;}"
        "th,td{border:1px solid #ddd;padding:8px;text-align:center;}"
        "th{background:#333;color:white;}"
        "tr:nth-child(even){background:#f9f9f9;}"
        "input[type=text]{padding:4px 8px;border:1px solid #ccc;border-radius:3px;}"
        "button{padding:5px 12px;background:#2196F3;color:white;border:none;border-radius:3px;cursor:pointer;}"
        "button:hover{background:#1976D2;}"
        "</style></head><body>");

    offset += snprintf(buf + offset, sizeof(buf) - offset,
        "<h1>人脸门禁控制面板</h1>"
        "<div class='nav'>"
        "<a href='/?mode=log'>考勤记录</a>"
        "<a href='/?mode=users' class='active'>人员管理</a>"
        "</div>"
        "<div class='card'><table>"
        "<tr><th>内部ID</th><th>显示名称</th><th>编辑</th></tr>");

    FILE *fp = fopen(ENROLL_FILE, "r");
    if (fp) {
        char internal_id[MAX_LINE] = {0};
        char display_name[MAX_LINE] = {0};
        while (fgets(line, sizeof(line), fp)) {
            size_t len = strlen(line);
            while (len > 0 && (line[len-1] == '\n' || line[len-1] == '\r'))
                line[--len] = '\0';
            if (len == 0) continue;

            char *comma = strchr(line, ',');
            if (comma) {
                *comma = '\0';
                strncpy(internal_id, line, sizeof(internal_id) - 1);
                strncpy(display_name, comma + 1, sizeof(display_name) - 1);
            } else {
                strncpy(internal_id, line, sizeof(internal_id) - 1);
                strncpy(display_name, line, sizeof(display_name) - 1);
            }

            offset += snprintf(buf + offset, sizeof(buf) - offset,
                "<tr><td>%s</td><td>%s</td><td>"
                "<form action='/rename' method='GET'>"
                "<input type='hidden' name='internal_id' value='%s'>"
                "<input name='display_name' value='%s'>"
                "<button type='submit'>保存</button>"
                "</form></td></tr>",
                internal_id, display_name, internal_id, display_name);
        }
        fclose(fp);
    } else {
        offset += snprintf(buf + offset, sizeof(buf) - offset,
            "<tr><td colspan='3'>未找到人员文件</td></tr>");
    }

    offset += snprintf(buf + offset, sizeof(buf) - offset,
        "</table></div></body></html>");

    send_response(fd, 200, "text/html; charset=utf-8", buf);
}

/* ============================================================
 * Parse HTTP request line
 * ============================================================ */
static void parse_request(const char *req, char *method, char *path, char *query, size_t buf_size)
{
    method[0] = path[0] = query[0] = '\0';

    char line[MAX_LINE];
    const char *nl = strchr(req, '\n');
    if (!nl) return;
    size_t len = nl - req;
    if (len >= sizeof(line)) len = sizeof(line) - 1;
    memcpy(line, req, len);
    line[len] = '\0';

    char *saveptr = NULL;
    char *tok = strtok_r(line, " ", &saveptr);
    if (tok) strncpy(method, tok, buf_size - 1);
    tok = strtok_r(NULL, " ", &saveptr);
    if (!tok) return;

    /* Split path and query */
    char *qmark = strchr(tok, '?');
    if (qmark) {
        *qmark = '\0';
        strncpy(path, tok, buf_size - 1);
        strncpy(query, qmark + 1, buf_size - 1);
    } else {
        strncpy(path, tok, buf_size - 1);
    }
}

/* ============================================================
 * Main
 * ============================================================ */
int main(int argc, char *argv[])
{
    int port = 8080;
    if (argc > 1) {
        port = atoi(argv[1]);
        if (port <= 0 || port > 65535) port = 8080;
    }

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        perror("socket");
        return 1;
    }

    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);

    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(server_fd);
        return 1;
    }

    if (listen(server_fd, 5) < 0) {
        perror("listen");
        close(server_fd);
        return 1;
    }

    printf("人脸门禁控制面板\n");
    printf("Web服务器已启动，端口: %d\n", port);
    printf("浏览器访问: http://<板子IP>:%d\n", port);

    while (1) {
        struct sockaddr_in client_addr;
        socklen_t client_len = sizeof(client_addr);
        int client_fd = accept(server_fd, (struct sockaddr *)&client_addr, &client_len);
        if (client_fd < 0) {
            perror("accept");
            continue;
        }

        char req_buf[4096];
        int n = read(client_fd, req_buf, sizeof(req_buf) - 1);
        if (n <= 0) {
            close(client_fd);
            continue;
        }
        req_buf[n] = '\0';

        char method[64] = {0};
        char path[256] = {0};
        char query[1024] = {0};
        parse_request(req_buf, method, path, query, sizeof(path));

        if (strcmp(path, "/rename") == 0) {
            handle_rename(client_fd, query);
        } else {
            char mode[32] = {0};
            get_query_param(query, "mode", mode, sizeof(mode));

            if (strcmp(mode, "users") == 0) {
                handle_users(client_fd);
            } else {
                /* Default: log mode */
                handle_log(client_fd);
            }
        }

        close(client_fd);
    }

    close(server_fd);
    return 0;
}
