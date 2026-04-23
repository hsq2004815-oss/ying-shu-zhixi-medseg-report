#include "goahead.h"
#include "maintenance_api.h"
#include "image_processor_bridge.h"
#include "cJSON.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <dirent.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/wait.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#define NODE_STATE_FILE "data/node_state.json"
#define TRACE_RECORD_FILE "data/trace_records.json"
#define LOCAL_LOG_DIR "logs"
#define EDGE_RUNTIME_LOG_FILE "logs/edge-maintain.log"
#define EDGE_AGENT_LOG_FILE "logs/agent.log"
#define EDGE_UPGRADE_LOG_FILE "logs/upgrade.log"
#define LUNG_APP_PROFILE_FILE "data/lung_app_profile.json"
#define LUNG_APP_RUNTIME_LOG_FILE "logs/lung-function-service.log"
#define UPGRADE_TASK_FILE "data/upgrade_tasks.json"
#define CASE_STORE_FILE "data/cases.json"
#define INFERENCE_TASK_FILE "data/inference_tasks.json"
#define REVIEW_RECORD_FILE "data/review_records.json"
#define RUNTIME_CONFIG_FILE "data/runtime_config.json"
#define CASE_ROOT_DIR "data/cases"
#define DEFAULT_NODE_MODE "edge"
#define DEFAULT_SOFTWARE_VERSION "0.1.0"
#define MAX_JSON_FILE_SIZE 65536
#define LOG_BUFFER_SIZE 24576
#define MAX_PATH_TEXT 1024
#define MAX_OUTPUT_TEXT 16384
#define MAX_REPORT_TEXT_SIZE 32768
#define REPORT_EXPORT_SCRIPT "scripts/export_diagnosis_report.py"

typedef struct {
    double cpuUsage;
    double memoryUsage;
    double diskUsage;
    double load1;
    double load5;
    double load15;
    double memoryUsedMb;
    double memoryTotalMb;
    double diskUsedGb;
    double diskTotalGb;
    int processCount;
} NodeRuntimeSnapshot;

static cJSON *load_or_create_upgrade_tasks(void);
static cJSON *load_or_create_node_state(int touch_heartbeat);
static cJSON *load_or_create_case_store(void);
static cJSON *load_or_create_inference_tasks(void);
static cJSON *load_or_create_review_records(void);
static cJSON *load_or_create_runtime_config(void);
static void shell_quote(const char *src, char *dest, size_t size);

static void write_json_response(Webs *wp, cJSON *response)
{
    char *jsonString = NULL;

    websSetStatus(wp, 200);
    websWriteHeaders(wp, -1, 0);
    websWriteHeader(wp, "Content-Type", "application/json; charset=utf-8");
    websWriteEndHeaders(wp);

    jsonString = cJSON_Print(response);
    websWrite(wp, "%s", jsonString);

    free(jsonString);
    cJSON_Delete(response);
    websDone(wp);
}

static void write_text_response(Webs *wp, int status, const char *content_type, const char *body)
{
    const char *text = body ? body : "";

    websSetStatus(wp, status);
    websWriteHeaders(wp, (ssize) strlen(text), 0);
    websWriteHeader(wp, "Content-Type", content_type ? content_type : "text/plain; charset=utf-8");
    websWriteEndHeaders(wp);
    if (*text) {
        websWrite(wp, "%s", text);
    }
    websDone(wp);
}

static char *run_command(const char *command, char *buffer, size_t buffer_size)
{
    FILE *fp = NULL;
    size_t bytes_read = 0;

    memset(buffer, 0, buffer_size);
    fp = popen(command, "r");
    if (!fp) {
        logmsg(1, "maintenance command failed: %s, errno: %s", command, strerror(errno));
        return NULL;
    }

    bytes_read = fread(buffer, 1, buffer_size - 1, fp);
    pclose(fp);
    if (bytes_read == 0) {
        return NULL;
    }
    buffer[bytes_read] = '\0';
    while (bytes_read > 0 && (buffer[bytes_read - 1] == '\n' || buffer[bytes_read - 1] == '\r')) {
        buffer[--bytes_read] = '\0';
    }
    return buffer;
}

static int run_command_with_status(const char *command, char *buffer, size_t buffer_size, int *exit_code)
{
    FILE *fp = NULL;
    size_t total = 0;
    int status = 0;

    if (exit_code) {
        *exit_code = -1;
    }

    memset(buffer, 0, buffer_size);
    fp = popen(command, "r");
    if (!fp) {
        logmsg(1, "maintenance command failed: %s, errno: %s", command, strerror(errno));
        return -1;
    }

    while (!feof(fp) && total < buffer_size - 1) {
        size_t chunk = fread(buffer + total, 1, buffer_size - 1 - total, fp);
        if (chunk == 0) {
            break;
        }
        total += chunk;
    }
    buffer[total] = '\0';
    status = pclose(fp);
    if (exit_code) {
        *exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : status;
    }

    while (total > 0 && (buffer[total - 1] == '\n' || buffer[total - 1] == '\r')) {
        buffer[--total] = '\0';
    }
    return 0;
}

static void add_common_response(cJSON *response, cJSON *datas)
{
    cJSON_AddNumberToObject(response, "resp_code", 0);
    cJSON_AddStringToObject(response, "resp_msg", "success");
    cJSON_AddStringToObject(response, "resp_target", "null");
    cJSON_AddItemToObject(response, "datas", datas);
}

static void get_iso_time(char *buffer, size_t size)
{
    time_t now = time(NULL);
    struct tm tm_now;

    localtime_r(&now, &tm_now);
    strftime(buffer, size, "%Y-%m-%d %H:%M:%S", &tm_now);
}

static int file_exists(const char *path)
{
    return access(path, F_OK) == 0;
}

static void ensure_dir(const char *path)
{
    if (mkdir(path, 0755) != 0 && errno != EEXIST) {
        logmsg(1, "cannot create directory: %s, errno: %s", path, strerror(errno));
    }
}

static void ensure_dir_recursive(const char *path)
{
    char command[MAX_PATH_TEXT * 2];
    char quoted[MAX_PATH_TEXT * 2];
    shell_quote(path, quoted, sizeof(quoted));
    snprintf(command, sizeof(command), "mkdir -p %s", quoted);
    system(command);
}

static cJSON *load_json_file(const char *path)
{
    FILE *fp = NULL;
    long size = 0;
    char *buffer = NULL;
    cJSON *root = NULL;

    fp = fopen(path, "rb");
    if (!fp) {
        return NULL;
    }

    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (size <= 0 || size > MAX_JSON_FILE_SIZE) {
        fclose(fp);
        return NULL;
    }

    buffer = (char *) calloc((size_t) size + 1, 1);
    if (!buffer) {
        fclose(fp);
        return NULL;
    }

    if (fread(buffer, 1, (size_t) size, fp) != (size_t) size) {
        fclose(fp);
        free(buffer);
        return NULL;
    }
    fclose(fp);

    root = cJSON_Parse(buffer);
    free(buffer);
    return root;
}

static int save_json_file(const char *path, cJSON *root)
{
    FILE *fp = NULL;
    char *jsonString = NULL;

    jsonString = cJSON_Print(root);
    if (!jsonString) {
        return -1;
    }

    fp = fopen(path, "wb");
    if (!fp) {
        free(jsonString);
        return -1;
    }

    fwrite(jsonString, 1, strlen(jsonString), fp);
    fclose(fp);
    free(jsonString);
    return 0;
}

static int save_text_file(const char *path, const char *content)
{
    FILE *fp = NULL;
    const char *text = content ? content : "";

    fp = fopen(path, "wb");
    if (!fp) {
        return -1;
    }
    fwrite(text, 1, strlen(text), fp);
    fclose(fp);
    return 0;
}

static int copy_file_simple(const char *src, const char *dst)
{
    FILE *in = fopen(src, "rb");
    FILE *out = NULL;
    char buffer[8192];
    size_t bytes;

    if (!in) {
        return -1;
    }
    out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return -1;
    }
    while ((bytes = fread(buffer, 1, sizeof(buffer), in)) > 0) {
        if (fwrite(buffer, 1, bytes, out) != bytes) {
            fclose(in);
            fclose(out);
            return -1;
        }
    }
    fclose(in);
    fclose(out);
    return 0;
}

static const char *safe_case_name(const char *value, const char *fallback)
{
    return (value && *value) ? value : fallback;
}

static void join_path2(char *buffer, size_t size, const char *left, const char *right)
{
    snprintf(buffer, size, "%s/%s", left, right);
}

static void join_path3(char *buffer, size_t size, const char *first, const char *second, const char *third)
{
    snprintf(buffer, size, "%s/%s/%s", first, second, third);
}

static void append_bufferf(char *buffer, size_t size, const char *format, ...)
{
    size_t used = 0;
    va_list args;

    if (!buffer || !size || !format) {
        return;
    }
    used = strlen(buffer);
    if (used >= size - 1) {
        return;
    }

    va_start(args, format);
    vsnprintf(buffer + used, size - used, format, args);
    va_end(args);
}

static void create_case_id(char *buffer, size_t size)
{
    time_t now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    strftime(buffer, size, "case-%Y%m%d%H%M%S", &tm_now);
}

static int is_supported_image_file(const char *filename)
{
    const char *ext = strrchr(filename ? filename : "", '.');
    if (!ext) {
        return 0;
    }
    return strcasecmp(ext, ".png") == 0 || strcasecmp(ext, ".jpg") == 0 ||
        strcasecmp(ext, ".jpeg") == 0 || strcasecmp(ext, ".npz") == 0;
}

static int read_png_size(const char *path, int *width, int *height)
{
    unsigned char header[24];
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return -1;
    }
    if (fread(header, 1, sizeof(header), fp) != sizeof(header)) {
        fclose(fp);
        return -1;
    }
    fclose(fp);
    if (memcmp(header, "\x89PNG\r\n\x1a\n", 8) != 0) {
        return -1;
    }
    *width = (header[16] << 24) | (header[17] << 16) | (header[18] << 8) | header[19];
    *height = (header[20] << 24) | (header[21] << 16) | (header[22] << 8) | header[23];
    return 0;
}

static int read_jpeg_size(const char *path, int *width, int *height)
{
    FILE *fp = fopen(path, "rb");
    int c1, c2;
    if (!fp) {
        return -1;
    }
    c1 = fgetc(fp);
    c2 = fgetc(fp);
    if (c1 != 0xFF || c2 != 0xD8) {
        fclose(fp);
        return -1;
    }
    while (!feof(fp)) {
        int marker;
        int size;
        c1 = fgetc(fp);
        if (c1 != 0xFF) {
            continue;
        }
        do {
            marker = fgetc(fp);
        } while (marker == 0xFF);
        if (marker == EOF || marker == 0xD9) {
            break;
        }
        c1 = fgetc(fp);
        c2 = fgetc(fp);
        if (c1 == EOF || c2 == EOF) {
            break;
        }
        size = (c1 << 8) + c2;
        if (size < 2) {
            fclose(fp);
            return -1;
        }
        if ((marker >= 0xC0 && marker <= 0xC3) || (marker >= 0xC5 && marker <= 0xC7) ||
            (marker >= 0xC9 && marker <= 0xCB) || (marker >= 0xCD && marker <= 0xCF)) {
            fgetc(fp);
            c1 = fgetc(fp); c2 = fgetc(fp); *height = (c1 << 8) + c2;
            c1 = fgetc(fp); c2 = fgetc(fp); *width = (c1 << 8) + c2;
            fclose(fp);
            return 0;
        }
        fseek(fp, size - 2, SEEK_CUR);
    }
    fclose(fp);
    return -1;
}

static void get_image_size(const char *path, int *width, int *height)
{
    const char *ext = strrchr(path ? path : "", '.');
    *width = 0;
    *height = 0;
    if (!ext) {
        return;
    }
    if (strcasecmp(ext, ".png") == 0) {
        read_png_size(path, width, height);
    } else if (strcasecmp(ext, ".jpg") == 0 || strcasecmp(ext, ".jpeg") == 0) {
        read_jpeg_size(path, width, height);
    }
}

static void replace_text_token(const char *source, const char *token, const char *replacement, char *dest, size_t size)
{
    const char *cursor = source;
    size_t token_len = strlen(token);
    size_t used = 0;
    dest[0] = '\0';
    while (*cursor && used < size - 1) {
        const char *found = strstr(cursor, token);
        if (!found) {
            strncat(dest, cursor, size - strlen(dest) - 1);
            break;
        }
        strncat(dest, cursor, (size_t) (found - cursor) < size - strlen(dest) - 1 ? (size_t) (found - cursor) : size - strlen(dest) - 1);
        strncat(dest, replacement, size - strlen(dest) - 1);
        cursor = found + token_len;
        used = strlen(dest);
    }
}

static void shell_quote(const char *src, char *dest, size_t size)
{
    size_t used = 0;
    dest[0] = '\0';
    if (size < 3) {
        return;
    }
    dest[used++] = '\'';
    dest[used] = '\0';
    while (*src && used < size - 2) {
        if (*src == '\'') {
            strncat(dest, "'\\''", size - strlen(dest) - 1);
            used = strlen(dest);
        } else {
            dest[used++] = *src;
            dest[used] = '\0';
        }
        src++;
    }
    if (used < size - 1) {
        dest[used++] = '\'';
        dest[used] = '\0';
    }
}

static void set_string_field(cJSON *object, const char *name, const char *value)
{
    cJSON_DeleteItemFromObjectCaseSensitive(object, name);
    cJSON_AddStringToObject(object, name, value ? value : "");
}

static void set_number_field(cJSON *object, const char *name, int value)
{
    cJSON_DeleteItemFromObjectCaseSensitive(object, name);
    cJSON_AddNumberToObject(object, name, value);
}

static const char *get_json_string(cJSON *object, const char *name, const char *fallback)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (item && cJSON_IsString(item) && item->valuestring) {
        return item->valuestring;
    }
    return fallback;
}

static int get_json_int(cJSON *object, const char *name, int fallback)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (item && cJSON_IsNumber(item)) {
        return item->valueint;
    }
    return fallback;
}

static const char *get_json_scalar_text(cJSON *object, const char *name, char *buffer, size_t size, const char *fallback)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (!item) {
        return fallback;
    }
    if (cJSON_IsString(item) && item->valuestring) {
        return item->valuestring;
    }
    if (cJSON_IsNumber(item)) {
        snprintf(buffer, size, "%.4f", item->valuedouble);
        return buffer;
    }
    return fallback;
}

static void append_string_to_array(cJSON *array, const char *value)
{
    cJSON_AddItemToArray(array, cJSON_CreateString(value ? value : ""));
}

static int array_contains_string(cJSON *array, const char *value)
{
    int i;
    if (!array || !cJSON_IsArray(array) || !value || !*value) {
        return 0;
    }
    for (i = 0; i < cJSON_GetArraySize(array); ++i) {
        cJSON *item = cJSON_GetArrayItem(array, i);
        if (item && cJSON_IsString(item) && item->valuestring && strcmp(item->valuestring, value) == 0) {
            return 1;
        }
    }
    return 0;
}

static void append_unique_string_to_array(cJSON *array, const char *value)
{
    if (!array_contains_string(array, value)) {
        append_string_to_array(array, value);
    }
}

static void ensure_profile_string(cJSON *object, const char *name, const char *value, int *changed)
{
    if (!cJSON_GetObjectItemCaseSensitive(object, name)) {
        cJSON_AddStringToObject(object, name, value);
        if (changed) {
            *changed = 1;
        }
    }
}

static void replace_profile_log_paths(cJSON *profile, const char *rawPaths)
{
    cJSON *logPaths = cJSON_CreateArray();
    char *copy = NULL;
    char *token = NULL;
    char *saveptr = NULL;

    if (rawPaths && *rawPaths) {
        copy = sclone(rawPaths);
        if (copy) {
            for (token = strtok_r(copy, "\n,;", &saveptr); token; token = strtok_r(NULL, "\n,;", &saveptr)) {
                while (*token == ' ' || *token == '\t') {
                    token++;
                }
                token[strcspn(token, "\r")] = '\0';
                if (*token) {
                    append_unique_string_to_array(logPaths, token);
                }
            }
            wfree(copy);
        }
    }

    if (cJSON_GetArraySize(logPaths) == 0) {
        append_string_to_array(logPaths, LUNG_APP_RUNTIME_LOG_FILE);
    }

    cJSON_DeleteItemFromObjectCaseSensitive(profile, "logPaths");
    cJSON_AddItemToObject(profile, "logPaths", logPaths);
}

static int profile_uses_default_lung_config(cJSON *profile)
{
    cJSON *logPaths = cJSON_GetObjectItemCaseSensitive(profile, "logPaths");
    const char *processPattern = get_json_string(profile, "processPattern", "");
    const char *versionFile = get_json_string(profile, "versionFile", "");
    const char *startupCommand = get_json_string(profile, "startupCommand", "");
    const char *notes = get_json_string(profile, "notes", "");
    int hasDefaultLogs = 0;

    if (strcmp(processPattern, "lung-function-service|pulmonary-service") != 0) {
        return 0;
    }
    if (strcmp(versionFile, "/opt/lung_app/version.txt") != 0) {
        return 0;
    }
    if (strcmp(startupCommand, "/opt/lung_app/start.sh") != 0) {
        return 0;
    }
    if (strcmp(notes, "将 processPattern、versionFile 和 logPaths 替换为真实分割服务配置即可接入。") != 0) {
        return 0;
    }

    if (logPaths && cJSON_IsArray(logPaths) && cJSON_GetArraySize(logPaths) == 3) {
        cJSON *firstItem = cJSON_GetArrayItem(logPaths, 0);
        cJSON *secondItem = cJSON_GetArrayItem(logPaths, 1);
        cJSON *thirdItem = cJSON_GetArrayItem(logPaths, 2);
        const char *first = (firstItem && cJSON_IsString(firstItem) && firstItem->valuestring) ? firstItem->valuestring : "";
        const char *second = (secondItem && cJSON_IsString(secondItem) && secondItem->valuestring) ? secondItem->valuestring : "";
        const char *third = (thirdItem && cJSON_IsString(thirdItem) && thirdItem->valuestring) ? thirdItem->valuestring : "";
        hasDefaultLogs =
            strcmp(first, "/var/log/lung_app/app.log") == 0 &&
            strcmp(second, "/var/log/lung_app/error.log") == 0 &&
            strcmp(third, LUNG_APP_RUNTIME_LOG_FILE) == 0;
    }
    return hasDefaultLogs;
}

static cJSON *load_or_create_lung_app_profile(void)
{
    cJSON *profile = load_json_file(LUNG_APP_PROFILE_FILE);
    cJSON *logPaths = NULL;
    int changed = 0;

    if (!profile || !cJSON_IsObject(profile)) {
        if (profile) {
            cJSON_Delete(profile);
        }
        profile = cJSON_CreateObject();
        changed = 1;
    }

    ensure_profile_string(profile, "appName", "跨模态影像分割服务", &changed);
    ensure_profile_string(profile, "processPattern", "lung-function-service|pulmonary-service", &changed);
    ensure_profile_string(profile, "versionFile", "/opt/lung_app/version.txt", &changed);
    ensure_profile_string(profile, "startupCommand", "/opt/lung_app/start.sh", &changed);
    ensure_profile_string(profile, "notes", "将 processPattern、versionFile 和 logPaths 替换为真实分割服务配置即可接入。", &changed);

    logPaths = cJSON_GetObjectItemCaseSensitive(profile, "logPaths");
    if (!logPaths || !cJSON_IsArray(logPaths)) {
        cJSON_DeleteItemFromObjectCaseSensitive(profile, "logPaths");
        logPaths = cJSON_CreateArray();
        append_string_to_array(logPaths, "/var/log/lung_app/app.log");
        append_string_to_array(logPaths, "/var/log/lung_app/error.log");
        append_string_to_array(logPaths, LUNG_APP_RUNTIME_LOG_FILE);
        cJSON_AddItemToObject(profile, "logPaths", logPaths);
        changed = 1;
    }

    if (strcmp(get_json_string(profile, "processPattern", ""), "lung-function|pulmonary-service|goahead_prj") == 0) {
        set_string_field(profile, "processPattern", "lung-function-service|pulmonary-service");
        changed = 1;
    }

    if (changed) {
        save_json_file(LUNG_APP_PROFILE_FILE, profile);
    }
    return profile;
}

static void set_profile_string(cJSON *profile, const char *name, const char *value)
{
    if (value && *value) {
        set_string_field(profile, name, value);
    }
}

static void extract_process_token(const char *line, char *buffer, size_t size)
{
    char work[1024] = {0};
    char *first = NULL;
    char *second = NULL;

    strncpy(work, line ? line : "", sizeof(work) - 1);
    first = strtok(work, " \t");
    second = strtok(NULL, " \t");
    if (first && (strcmp(first, "python") == 0 || strcmp(first, "python3") == 0 || strcmp(first, "sh") == 0 || strcmp(first, "bash") == 0) && second) {
        first = second;
    }
    if (!first) {
        if (size > 0) {
            buffer[0] = '\0';
        }
        return;
    }
    first = strrchr(first, '/') ? strrchr(first, '/') + 1 : first;
    strncpy(buffer, first, size - 1);
    buffer[size - 1] = '\0';
}

static void build_process_pattern_from_lines(cJSON *lines, char *buffer, size_t size)
{
    int i;
    int used = 0;
    buffer[0] = '\0';

    for (i = 0; i < cJSON_GetArraySize(lines) && i < 3; ++i) {
        cJSON *item = cJSON_GetArrayItem(lines, i);
        char token[256] = {0};
        extract_process_token(get_json_string(item, "summary", ""), token, sizeof(token));
        if (!token[0]) {
            continue;
        }
        if (used > 0 && used < (int) size - 1) {
            buffer[used++] = '|';
            buffer[used] = '\0';
        }
        if (used < (int) size - 1) {
            strncat(buffer, token, size - strlen(buffer) - 1);
            used = (int) strlen(buffer);
        }
    }
}

static void collect_lines_from_command(const char *command, cJSON *array, int max_items)
{
    char buffer[8192] = {0};
    if (run_command(command, buffer, sizeof(buffer))) {
        char *line = strtok(buffer, "\n");
        while (line && cJSON_GetArraySize(array) < max_items) {
            cJSON *item = cJSON_CreateObject();
            cJSON_AddStringToObject(item, "summary", line);
            cJSON_AddItemToArray(array, item);
            line = strtok(NULL, "\n");
        }
    }
}

static cJSON *auto_detect_lung_app_profile(cJSON *profile)
{
    cJSON *detection = cJSON_CreateObject();
    cJSON *processes = cJSON_CreateArray();
    cJSON *logCandidates = cJSON_CreateArray();
    cJSON *versionCandidates = cJSON_CreateArray();
    char processPattern[512] = {0};
    char firstVersionFile[512] = {0};
    char logPathRaw[2048] = {0};
    int i;

    collect_lines_from_command(
        "ps -eo args --no-headers 2>/dev/null | grep -Ei 'lung|pulmonary|spiro|spirom|respir|breath' | grep -v grep | head -n 8",
        processes, 8);
    collect_lines_from_command(
        "find /var/log /opt /home -maxdepth 4 -type f 2>/dev/null | grep -Ei 'lung|pulmonary|spiro|spirom|respir|breath' | head -n 8",
        logCandidates, 8);
    collect_lines_from_command(
        "find /opt /home /usr/local -maxdepth 4 -type f \\( -name 'version.txt' -o -name '*version*.txt' -o -name '*.version' \\) 2>/dev/null | grep -Ei 'lung|pulmonary|spiro|spirom|respir|breath' | head -n 5",
        versionCandidates, 5);

    build_process_pattern_from_lines(processes, processPattern, sizeof(processPattern));
    if (processPattern[0]) {
        set_profile_string(profile, "processPattern", processPattern);
    }

    if (cJSON_GetArraySize(versionCandidates) > 0) {
        cJSON *first = cJSON_GetArrayItem(versionCandidates, 0);
        strncpy(firstVersionFile, get_json_string(first, "summary", ""), sizeof(firstVersionFile) - 1);
        set_profile_string(profile, "versionFile", firstVersionFile);
    }

    for (i = 0; i < cJSON_GetArraySize(logCandidates) && i < 6; ++i) {
        cJSON *item = cJSON_GetArrayItem(logCandidates, i);
        const char *line = get_json_string(item, "summary", "");
        if (line && *line) {
            if (logPathRaw[0]) {
                strncat(logPathRaw, "\n", sizeof(logPathRaw) - strlen(logPathRaw) - 1);
            }
            strncat(logPathRaw, line, sizeof(logPathRaw) - strlen(logPathRaw) - 1);
        }
    }
    if (logPathRaw[0]) {
        replace_profile_log_paths(profile, logPathRaw);
    }

    save_json_file(LUNG_APP_PROFILE_FILE, profile);

    cJSON_AddItemToObject(detection, "processCandidates", processes);
    cJSON_AddItemToObject(detection, "logCandidates", logCandidates);
    cJSON_AddItemToObject(detection, "versionCandidates", versionCandidates);
    cJSON_AddStringToObject(detection, "summary",
        cJSON_GetArraySize(processes) > 0 || cJSON_GetArraySize(logCandidates) > 0 || cJSON_GetArraySize(versionCandidates) > 0
            ? "已根据当前 Linux 环境自动识别并回填分割服务候选配置。"
            : "当前没有找到明显的分割服务候选进程或日志，请手动填写。");
    return detection;
}

static void get_hostname_value(char *buffer, size_t size)
{
    if (gethostname(buffer, size - 1) != 0) {
        strncpy(buffer, "edge-node", size - 1);
    }
    buffer[size - 1] = '\0';
}

static void get_machine_id_value(char *buffer, size_t size)
{
    FILE *fp = fopen("/etc/machine-id", "r");
    if (!fp) {
        strncpy(buffer, "localnode", size - 1);
        buffer[size - 1] = '\0';
        return;
    }

    if (!fgets(buffer, (int) size, fp)) {
        strncpy(buffer, "localnode", size - 1);
        buffer[size - 1] = '\0';
    }
    fclose(fp);
    buffer[strcspn(buffer, "\r\n")] = '\0';
    if (strlen(buffer) > 12) {
        buffer[12] = '\0';
    }
}

static void get_node_id_value(char *buffer, size_t size)
{
    char machine_id[64] = {0};
    get_machine_id_value(machine_id, sizeof(machine_id));
    snprintf(buffer, size, "edge-%s", machine_id);
}

static void format_uptime_value(long uptime_seconds, char *buffer, size_t size)
{
    long days = uptime_seconds / 86400;
    long hours = (uptime_seconds % 86400) / 3600;
    long minutes = (uptime_seconds % 3600) / 60;

    if (days > 0) {
        snprintf(buffer, size, "%ldd %ldh %ldm", days, hours, minutes);
    } else if (hours > 0) {
        snprintf(buffer, size, "%ldh %ldm", hours, minutes);
    } else {
        snprintf(buffer, size, "%ldm", minutes);
    }
}

static void get_distro_value(char *buffer, size_t size)
{
    FILE *fp = fopen("/etc/os-release", "r");
    char line[256] = {0};

    if (!fp) {
        strncpy(buffer, "Linux", size - 1);
        buffer[size - 1] = '\0';
        return;
    }

    while (fgets(line, sizeof(line), fp)) {
        if (strncmp(line, "PRETTY_NAME=", 12) == 0) {
            char *value = line + 12;
            value[strcspn(value, "\r\n")] = '\0';
            if (value[0] == '"' || value[0] == '\'') {
                size_t len = strlen(value);
                if (len >= 2) {
                    value[len - 1] = '\0';
                    value++;
                }
            }
            strncpy(buffer, value, size - 1);
            buffer[size - 1] = '\0';
            fclose(fp);
            return;
        }
    }

    fclose(fp);
    strncpy(buffer, "Linux", size - 1);
    buffer[size - 1] = '\0';
}

static void get_cpu_model_value(char *buffer, size_t size)
{
    FILE *fp = fopen("/proc/cpuinfo", "r");
    char line[256] = {0};

    if (!fp) {
        strncpy(buffer, "unknown", size - 1);
        buffer[size - 1] = '\0';
        return;
    }

    while (fgets(line, sizeof(line), fp)) {
        if (strncmp(line, "model name", 10) == 0) {
            char *value = strchr(line, ':');
            if (value) {
                value++;
                while (*value == ' ' || *value == '\t') {
                    value++;
                }
                value[strcspn(value, "\r\n")] = '\0';
                strncpy(buffer, value, size - 1);
                buffer[size - 1] = '\0';
                fclose(fp);
                return;
            }
        }
    }

    fclose(fp);
    strncpy(buffer, "unknown", size - 1);
    buffer[size - 1] = '\0';
}

static int read_cpu_times(unsigned long long *idle, unsigned long long *total)
{
    FILE *fp = fopen("/proc/stat", "r");
    char line[256] = {0};
    unsigned long long user = 0;
    unsigned long long nice = 0;
    unsigned long long system = 0;
    unsigned long long idle_time = 0;
    unsigned long long iowait = 0;
    unsigned long long irq = 0;
    unsigned long long softirq = 0;
    unsigned long long steal = 0;

    if (!fp) {
        return -1;
    }

    if (!fgets(line, sizeof(line), fp)) {
        fclose(fp);
        return -1;
    }
    fclose(fp);

    if (sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
            &user, &nice, &system, &idle_time, &iowait, &irq, &softirq, &steal) < 4) {
        return -1;
    }

    *idle = idle_time + iowait;
    *total = user + nice + system + idle_time + iowait + irq + softirq + steal;
    return 0;
}

static double get_cpu_usage_percent(void)
{
    unsigned long long idle1 = 0, total1 = 0;
    unsigned long long idle2 = 0, total2 = 0;
    unsigned long long idle_delta = 0, total_delta = 0;

    if (read_cpu_times(&idle1, &total1) != 0) {
        return 0.0;
    }
    usleep(120000);
    if (read_cpu_times(&idle2, &total2) != 0) {
        return 0.0;
    }

    idle_delta = idle2 - idle1;
    total_delta = total2 - total1;
    if (total_delta == 0) {
        return 0.0;
    }

    return 100.0 * (1.0 - (double) idle_delta / (double) total_delta);
}

static int count_processes(void)
{
    char buffer[64] = {0};
    if (!run_command("ps -e --no-headers 2>/dev/null | wc -l", buffer, sizeof(buffer))) {
        return 0;
    }
    return atoi(buffer);
}

static void collect_runtime_snapshot(NodeRuntimeSnapshot *snapshot)
{
    struct sysinfo info;
    struct statvfs fs;
    double loads[3] = {0.0, 0.0, 0.0};

    memset(snapshot, 0, sizeof(*snapshot));
    snapshot->cpuUsage = get_cpu_usage_percent();
    snapshot->processCount = count_processes();

    if (sysinfo(&info) == 0) {
        double unit = (double) info.mem_unit;
        double total = (double) info.totalram * unit;
        double free = (double) info.freeram * unit;
        double used = total - free;

        snapshot->memoryTotalMb = total / 1024.0 / 1024.0;
        snapshot->memoryUsedMb = used / 1024.0 / 1024.0;
        if (total > 0.0) {
            snapshot->memoryUsage = used * 100.0 / total;
        }
    }

    if (statvfs("/", &fs) == 0) {
        double total = (double) fs.f_blocks * (double) fs.f_frsize;
        double free = (double) fs.f_bavail * (double) fs.f_frsize;
        double used = total - free;

        snapshot->diskTotalGb = total / 1024.0 / 1024.0 / 1024.0;
        snapshot->diskUsedGb = used / 1024.0 / 1024.0 / 1024.0;
        if (total > 0.0) {
            snapshot->diskUsage = used * 100.0 / total;
        }
    }

    if (getloadavg(loads, 3) == 3) {
        snapshot->load1 = loads[0];
        snapshot->load5 = loads[1];
        snapshot->load15 = loads[2];
    }
}

static void get_primary_ip(char *buffer, size_t size)
{
    struct ifaddrs *ifaddr = NULL;
    struct ifaddrs *ifa = NULL;

    strncpy(buffer, "127.0.0.1", size - 1);
    buffer[size - 1] = '\0';

    if (getifaddrs(&ifaddr) != 0) {
        return;
    }

    for (ifa = ifaddr; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || !ifa->ifa_name || strcmp(ifa->ifa_name, "lo") == 0) {
            continue;
        }
        if (ifa->ifa_addr->sa_family == AF_INET) {
            struct sockaddr_in *addr = (struct sockaddr_in *) ifa->ifa_addr;
            if (inet_ntop(AF_INET, &addr->sin_addr, buffer, (socklen_t) size)) {
                freeifaddrs(ifaddr);
                return;
            }
        }
    }

    freeifaddrs(ifaddr);
}

static const char *process_status(const char *pattern, char *buffer, size_t size)
{
    char command[256] = {0};
    snprintf(command, sizeof(command), "pgrep -f \"%s\" >/dev/null 2>&1 && printf running || printf stopped", pattern);
    if (!run_command(command, buffer, size)) {
        return "unknown";
    }
    return buffer;
}

static int process_count_for_pattern(const char *pattern)
{
    char command[256] = {0};
    char buffer[64] = {0};

    snprintf(command, sizeof(command), "pgrep -fc \"%s\" 2>/dev/null || printf 0", pattern);
    if (!run_command(command, buffer, sizeof(buffer))) {
        return 0;
    }
    return atoi(buffer);
}

static int serial_port_available(void)
{
    return access("/dev/ttyUSB0", F_OK) == 0 ||
        access("/dev/ttyS0", F_OK) == 0 ||
        access("/dev/ttyAMA0", F_OK) == 0;
}

static const char *health_status_from_snapshot(const NodeRuntimeSnapshot *snapshot)
{
    if (snapshot->cpuUsage >= 95.0 || snapshot->memoryUsage >= 95.0 || snapshot->diskUsage >= 95.0) {
        return "critical";
    }
    if (snapshot->cpuUsage >= 80.0 || snapshot->memoryUsage >= 85.0 || snapshot->diskUsage >= 85.0) {
        return "warning";
    }
    return "healthy";
}

static const char *health_summary_from_snapshot(const NodeRuntimeSnapshot *snapshot)
{
    if (snapshot->cpuUsage >= 95.0 || snapshot->memoryUsage >= 95.0 || snapshot->diskUsage >= 95.0) {
        return "推理节点存在高资源占用风险，建议尽快检查进程与磁盘空间。";
    }
    if (snapshot->cpuUsage >= 80.0 || snapshot->memoryUsage >= 85.0 || snapshot->diskUsage >= 85.0) {
        return "推理节点运行中存在资源压力，建议持续观察并准备维护。";
    }
    return "推理节点运行平稳，资源与服务状态正常。";
}

static void ensure_file_with_seed(const char *path, const char *seed)
{
    FILE *fp = NULL;

    if (file_exists(path)) {
        return;
    }

    fp = fopen(path, "wb");
    if (!fp) {
        logmsg(1, "cannot create file: %s, errno: %s", path, strerror(errno));
        return;
    }

    if (seed && *seed) {
        fwrite(seed, 1, strlen(seed), fp);
    }
    fclose(fp);
}

static void to_lower_copy(const char *input, char *output, size_t size)
{
    size_t i = 0;

    if (size == 0) {
        return;
    }
    for (; input && input[i] != '\0' && i < size - 1; ++i) {
        output[i] = (char) tolower((unsigned char) input[i]);
    }
    output[i] = '\0';
}

static const char *detect_log_level(const char *line)
{
    char lower[1024] = {0};
    to_lower_copy(line, lower, sizeof(lower));

    if (strstr(lower, "fatal") || strstr(lower, "panic") || strstr(lower, "critical")) {
        return "critical";
    }
    if (strstr(lower, "error") || strstr(lower, "failed") || strstr(lower, "exception")) {
        return "error";
    }
    if (strstr(lower, "warn") || strstr(lower, "timeout") || strstr(lower, "degraded")) {
        return "warning";
    }
    if (strstr(lower, "debug") || strstr(lower, "trace")) {
        return "debug";
    }
    return "info";
}

static void increment_log_level_counter(cJSON *summary, const char *level)
{
    const char *key = "infoCount";
    cJSON *item = NULL;

    if (strcmp(level, "critical") == 0) {
        key = "criticalCount";
    } else if (strcmp(level, "error") == 0) {
        key = "errorCount";
    } else if (strcmp(level, "warning") == 0) {
        key = "warningCount";
    } else if (strcmp(level, "debug") == 0) {
        key = "debugCount";
    }

    item = cJSON_GetObjectItemCaseSensitive(summary, key);
    if (item && cJSON_IsNumber(item)) {
        item->valuedouble += 1;
        item->valueint = (int) item->valuedouble;
    }
}

static void add_recent_log_item(cJSON *recent, const char *source, const char *level, const char *line)
{
    cJSON *item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "source", source);
    cJSON_AddStringToObject(item, "level", level);
    cJSON_AddStringToObject(item, "line", line);
    cJSON_AddItemToArray(recent, item);
}

static void add_issue_item(cJSON *issues, const char *source, const char *level, const char *line)
{
    cJSON *item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "source", source);
    cJSON_AddStringToObject(item, "level", level);
    cJSON_AddStringToObject(item, "line", line);
    cJSON_AddItemToArray(issues, item);
}

static void append_source_item(cJSON *sources, const char *name, const char *path, const char *status,
    int count, const char *lastLevel, const char *description)
{
    cJSON *item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "name", name);
    cJSON_AddStringToObject(item, "path", path);
    cJSON_AddStringToObject(item, "status", status);
    cJSON_AddNumberToObject(item, "count", count);
    cJSON_AddStringToObject(item, "lastLevel", lastLevel);
    cJSON_AddStringToObject(item, "description", description);
    cJSON_AddItemToArray(sources, item);
}

static int parse_log_text(const char *source, const char *text, cJSON *summary, cJSON *recent, cJSON *issues)
{
    char *copy = NULL;
    char *line = NULL;
    char *saveptr = NULL;
    int count = 0;
    int issueCount = 0;
    const int maxRecent = 36;
    const int maxIssues = 12;

    if (!text || !*text) {
        return 0;
    }

    copy = sclone(text);
    if (!copy) {
        return 0;
    }

    line = strtok_r(copy, "\n", &saveptr);
    while (line) {
        const char *level = detect_log_level(line);
        if (*line) {
            count++;
            increment_log_level_counter(summary, level);
            {
                cJSON *totalItem = cJSON_GetObjectItemCaseSensitive(summary, "totalCount");
                if (totalItem && cJSON_IsNumber(totalItem)) {
                    totalItem->valuedouble += 1;
                    totalItem->valueint = (int) totalItem->valuedouble;
                }
            }
            if (cJSON_GetArraySize(recent) < maxRecent) {
                add_recent_log_item(recent, source, level, line);
            }
            if ((strcmp(level, "critical") == 0 || strcmp(level, "error") == 0 || strcmp(level, "warning") == 0)
                    && issueCount < maxIssues) {
                add_issue_item(issues, source, level, line);
                issueCount++;
            }
        }
        line = strtok_r(NULL, "\n", &saveptr);
    }

    wfree(copy);
    return count;
}

static int collect_command_logs(const char *source, const char *command, cJSON *summary, cJSON *recent, cJSON *issues)
{
    char buffer[LOG_BUFFER_SIZE] = {0};
    if (!run_command(command, buffer, sizeof(buffer))) {
        return 0;
    }
    return parse_log_text(source, buffer, summary, recent, issues);
}

static int collect_file_logs(const char *source, const char *path, cJSON *summary, cJSON *recent, cJSON *issues)
{
    char command[512] = {0};
    if (!file_exists(path)) {
        return 0;
    }
    snprintf(command, sizeof(command), "tail -n 40 '%s' 2>/dev/null", path);
    return collect_command_logs(source, command, summary, recent, issues);
}

static void read_first_line_from_file(const char *path, char *buffer, size_t size)
{
    FILE *fp = fopen(path, "r");
    if (!fp) {
        if (size > 0) {
            buffer[0] = '\0';
        }
        return;
    }
    if (!fgets(buffer, (int) size, fp)) {
        buffer[0] = '\0';
    }
    fclose(fp);
    buffer[strcspn(buffer, "\r\n")] = '\0';
}

static cJSON *build_lung_app_snapshot(void)
{
    cJSON *datas = cJSON_CreateObject();
    cJSON *profile = load_or_create_lung_app_profile();
    cJSON *profileView = cJSON_CreateObject();
    cJSON *runtime = cJSON_CreateObject();
    cJSON *processes = cJSON_CreateArray();
    cJSON *logs = cJSON_CreateArray();
    cJSON *logPaths = cJSON_GetObjectItemCaseSensitive(profile, "logPaths");
    const char *appName = get_json_string(profile, "appName", "跨模态影像分割服务");
    const char *pattern = get_json_string(profile, "processPattern", "lung-function");
    const char *versionFile = get_json_string(profile, "versionFile", "/opt/lung_app/version.txt");
    const char *startupCommand = get_json_string(profile, "startupCommand", "/opt/lung_app/start.sh");
    const char *notes = get_json_string(profile, "notes", "");
    char command[512] = {0};
    char buffer[8192] = {0};
    char version_text[128] = {0};
    char now_text[64] = {0};
    int instance_count = 0;
    int available_log_count = 0;
    int i = 0;

    get_iso_time(now_text, sizeof(now_text));

    cJSON_AddStringToObject(profileView, "appName", appName);
    cJSON_AddStringToObject(profileView, "processPattern", pattern);
    cJSON_AddStringToObject(profileView, "versionFile", versionFile);
    cJSON_AddStringToObject(profileView, "startupCommand", startupCommand);
    cJSON_AddStringToObject(profileView, "notes", notes);
    cJSON_AddItemToObject(profileView, "logPaths", cJSON_Duplicate(logPaths, 1));

    if (file_exists(versionFile)) {
        read_first_line_from_file(versionFile, version_text, sizeof(version_text));
    }
    if (!version_text[0]) {
        cJSON *nodeState = load_or_create_node_state(0);
        strncpy(version_text, get_json_string(nodeState, "softwareVersion", DEFAULT_SOFTWARE_VERSION), sizeof(version_text) - 1);
        version_text[sizeof(version_text) - 1] = '\0';
        cJSON_Delete(nodeState);
    }

    snprintf(command, sizeof(command), "ps -eo pid,etime,%%cpu,%%mem,args --sort=-%%cpu 2>/dev/null | grep -E '%s' | grep -v grep | head -n 6", pattern);
    if (run_command(command, buffer, sizeof(buffer))) {
        char *line = strtok(buffer, "\n");
        while (line) {
            cJSON *item = cJSON_CreateObject();
            cJSON_AddStringToObject(item, "summary", line);
            cJSON_AddItemToArray(processes, item);
            instance_count++;
            line = strtok(NULL, "\n");
        }
    }

    cJSON_AddStringToObject(runtime, "status", instance_count > 0 ? "running" : "waiting");
    cJSON_AddBoolToObject(runtime, "detected", instance_count > 0 ? 1 : 0);
    cJSON_AddNumberToObject(runtime, "instanceCount", instance_count);
    cJSON_AddStringToObject(runtime, "version", version_text[0] ? version_text : DEFAULT_SOFTWARE_VERSION);
    cJSON_AddStringToObject(runtime, "versionSource", file_exists(versionFile) ? versionFile : "node_state.softwareVersion");
    cJSON_AddStringToObject(runtime, "monitoredAt", now_text);

    if (logPaths && cJSON_IsArray(logPaths)) {
        for (i = 0; i < cJSON_GetArraySize(logPaths); ++i) {
            cJSON *pathItem = cJSON_GetArrayItem(logPaths, i);
            if (pathItem && cJSON_IsString(pathItem) && pathItem->valuestring) {
                const char *logPath = pathItem->valuestring;
                cJSON *logItem = cJSON_CreateObject();
                char preview[2048] = {0};
                cJSON_AddStringToObject(logItem, "path", logPath);
                if (file_exists(logPath)) {
                    char tailCmd[512] = {0};
                    snprintf(tailCmd, sizeof(tailCmd), "tail -n 8 '%s' 2>/dev/null", logPath);
                    run_command(tailCmd, preview, sizeof(preview));
                    cJSON_AddStringToObject(logItem, "status", "ready");
                    cJSON_AddStringToObject(logItem, "preview", preview[0] ? preview : "log file is empty");
                    available_log_count++;
                } else {
                    cJSON_AddStringToObject(logItem, "status", "missing");
                    cJSON_AddStringToObject(logItem, "preview", "log file not found");
                }
                cJSON_AddItemToArray(logs, logItem);
            }
        }
    }

    cJSON_AddNumberToObject(runtime, "availableLogCount", available_log_count);
    cJSON_AddItemToObject(datas, "profile", profileView);
    cJSON_AddItemToObject(datas, "runtime", runtime);
    cJSON_AddItemToObject(datas, "processes", processes);
    cJSON_AddItemToObject(datas, "logs", logs);
    cJSON_Delete(profile);
    return datas;
}

static void append_trace_record(const char *category, const char *content, const char *result)
{
    cJSON *records = load_json_file(TRACE_RECORD_FILE);
    cJSON *item = NULL;
    char now_text[64] = {0};

    if (!records || !cJSON_IsArray(records)) {
        if (records) {
            cJSON_Delete(records);
        }
        records = cJSON_CreateArray();
    }

    get_iso_time(now_text, sizeof(now_text));
    item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "time", now_text);
    cJSON_AddStringToObject(item, "category", category);
    cJSON_AddStringToObject(item, "content", content);
    cJSON_AddStringToObject(item, "result", result);
    cJSON_AddItemToArray(records, item);

    while (cJSON_GetArraySize(records) > 50) {
        cJSON_DeleteItemFromArray(records, 0);
    }

    save_json_file(TRACE_RECORD_FILE, records);
    cJSON_Delete(records);
}

static cJSON *load_or_create_node_state(int touch_heartbeat)
{
    cJSON *state = load_json_file(NODE_STATE_FILE);
    char node_id[64] = {0};
    char hostname[128] = {0};
    char ip[64] = {0};
    char now_text[64] = {0};
    struct sysinfo info;
    char uptime[128] = {0};

    if (!state || !cJSON_IsObject(state)) {
        if (state) {
            cJSON_Delete(state);
        }
        state = cJSON_CreateObject();
    }

    get_node_id_value(node_id, sizeof(node_id));
    get_hostname_value(hostname, sizeof(hostname));
    get_primary_ip(ip, sizeof(ip));
    get_iso_time(now_text, sizeof(now_text));

    if (sysinfo(&info) == 0) {
        format_uptime_value(info.uptime, uptime, sizeof(uptime));
    } else {
        strncpy(uptime, "unknown", sizeof(uptime) - 1);
        uptime[sizeof(uptime) - 1] = '\0';
    }

    if (!cJSON_GetObjectItemCaseSensitive(state, "registeredAt")) {
        set_string_field(state, "registeredAt", now_text);
        append_trace_record("节点注册", "创建边缘节点基础注册信息。", "完成");
    }

    set_string_field(state, "nodeId", node_id);
    set_string_field(state, "hostname", hostname);
    set_string_field(state, "ip", ip);
    set_string_field(state, "uptime", uptime);
    set_string_field(state, "mode", DEFAULT_NODE_MODE);
    set_string_field(state, "softwareVersion", DEFAULT_SOFTWARE_VERSION);
    set_string_field(state, "updatedAt", now_text);

    if (!cJSON_GetObjectItemCaseSensitive(state, "heartbeatCount")) {
        set_number_field(state, "heartbeatCount", 0);
    }
    if (!cJSON_GetObjectItemCaseSensitive(state, "validationStatus")) {
        set_string_field(state, "validationStatus", "pending");
    }
    if (!cJSON_GetObjectItemCaseSensitive(state, "patrolStatus")) {
        set_string_field(state, "patrolStatus", "pending");
    }
    if (!cJSON_GetObjectItemCaseSensitive(state, "configBaselineVersion")) {
        set_string_field(state, "configBaselineVersion", get_json_string(state, "softwareVersion", DEFAULT_SOFTWARE_VERSION));
    }
    if (!cJSON_GetObjectItemCaseSensitive(state, "configBaselineAt")) {
        set_string_field(state, "configBaselineAt", get_json_string(state, "registeredAt", now_text));
    }

    if (touch_heartbeat) {
        int heartbeatCount = get_json_int(state, "heartbeatCount", 0) + 1;
        set_number_field(state, "heartbeatCount", heartbeatCount);
        set_string_field(state, "lastHeartbeatAt", now_text);
        append_trace_record("节点心跳", "边缘节点完成一次状态上报。", "完成");
    } else if (!cJSON_GetObjectItemCaseSensitive(state, "lastHeartbeatAt")) {
        set_string_field(state, "lastHeartbeatAt", now_text);
    }

    save_json_file(NODE_STATE_FILE, state);
    return state;
}

static cJSON *load_or_create_trace_records(void)
{
    cJSON *records = load_json_file(TRACE_RECORD_FILE);
    if (!records || !cJSON_IsArray(records)) {
        if (records) {
            cJSON_Delete(records);
        }
        records = cJSON_CreateArray();
        save_json_file(TRACE_RECORD_FILE, records);
        cJSON_Delete(records);
        append_trace_record("部署记录", "初始化 edge_maintain_prj 维护工程底座。", "完成");
        records = load_json_file(TRACE_RECORD_FILE);
        if (!records || !cJSON_IsArray(records)) {
            if (records) {
                cJSON_Delete(records);
            }
            records = cJSON_CreateArray();
        }
    }
    return records;
}

static void update_node_state_checkpoint(const char *time_field, const char *time_value,
    const char *status_field, const char *status_value,
    const char *version_field, const char *version_value)
{
    cJSON *state = load_or_create_node_state(0);

    if (time_field && *time_field && time_value && *time_value) {
        set_string_field(state, time_field, time_value);
    }
    if (status_field && *status_field && status_value && *status_value) {
        set_string_field(state, status_field, status_value);
    }
    if (version_field && *version_field && version_value && *version_value) {
        set_string_field(state, version_field, version_value);
    }
    if (time_value && *time_value) {
        set_string_field(state, "updatedAt", time_value);
    }

    save_json_file(NODE_STATE_FILE, state);
    cJSON_Delete(state);
}

static int get_directory_file_count(const char *path)
{
    char command[512] = {0};
    char buffer[64] = {0};

    snprintf(command, sizeof(command), "find '%s' -maxdepth 1 -type f 2>/dev/null | wc -l", path);
    if (!run_command(command, buffer, sizeof(buffer))) {
        return 0;
    }
    return atoi(buffer);
}

static cJSON *find_latest_task_by_action(cJSON *tasks, const char *action)
{
    int index = cJSON_GetArraySize(tasks) - 1;
    for (; index >= 0; --index) {
        cJSON *item = cJSON_GetArrayItem(tasks, index);
        if (strcmp(get_json_string(item, "action", ""), action) == 0) {
            return item;
        }
    }
    return NULL;
}

static void add_trace_checkpoint(cJSON *checkpoints, const char *title, const char *value,
    const char *status, const char *detail)
{
    cJSON *item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "title", title);
    cJSON_AddStringToObject(item, "value", value && *value ? value : "-");
    cJSON_AddStringToObject(item, "status", status && *status ? status : "unknown");
    cJSON_AddStringToObject(item, "detail", detail && *detail ? detail : "-");
    cJSON_AddItemToArray(checkpoints, item);
}

static cJSON *ensure_trace_category_item(cJSON *categories, const char *name)
{
    int size = cJSON_GetArraySize(categories);
    int i;

    for (i = 0; i < size; ++i) {
        cJSON *item = cJSON_GetArrayItem(categories, i);
        if (strcmp(get_json_string(item, "name", ""), name) == 0) {
            return item;
        }
    }

    {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "name", name);
        cJSON_AddNumberToObject(item, "count", 0);
        cJSON_AddStringToObject(item, "lastTime", "-");
        cJSON_AddStringToObject(item, "lastResult", "-");
        cJSON_AddStringToObject(item, "status", "unknown");
        cJSON_AddItemToArray(categories, item);
        return item;
    }
}

static void add_trace_asset(cJSON *assets, const char *name, const char *path,
    const char *status, const char *detail)
{
    cJSON *item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "name", name);
    cJSON_AddStringToObject(item, "path", path);
    cJSON_AddStringToObject(item, "status", status);
    cJSON_AddStringToObject(item, "detail", detail);
    cJSON_AddItemToArray(assets, item);
}

static cJSON *build_trace_snapshot(void)
{
    cJSON *datas = cJSON_CreateObject();
    cJSON *summary = cJSON_CreateObject();
    cJSON *categories = cJSON_CreateArray();
    cJSON *checkpoints = cJSON_CreateArray();
    cJSON *recent = cJSON_CreateArray();
    cJSON *assets = cJSON_CreateArray();
    cJSON *records = load_or_create_trace_records();
    cJSON *tasks = load_or_create_upgrade_tasks();
    cJSON *node = load_or_create_node_state(0);
    cJSON *latestUpgrade = find_latest_task_by_action(tasks, "remote-upgrade");
    cJSON *latestBundle = find_latest_task_by_action(tasks, "collect-logs");
    int total = cJSON_GetArraySize(records);
    int successCount = 0;
    int pendingCount = 0;
    int failedCount = 0;
    int i = 0;
    int bundleCount = 0;
    char detail[256] = {0};

    for (i = 0; i < total; ++i) {
        cJSON *item = cJSON_GetArrayItem(records, i);
        const char *category = get_json_string(item, "category", "未分类");
        const char *time_text = get_json_string(item, "time", "-");
        const char *result = get_json_string(item, "result", "待处理");
        cJSON *stat = ensure_trace_category_item(categories, category);
        int count = get_json_int(stat, "count", 0) + 1;

        set_number_field(stat, "count", count);
        set_string_field(stat, "lastTime", time_text);
        set_string_field(stat, "lastResult", result);

        if (strcmp(result, "失败") == 0) {
            failedCount++;
            set_string_field(stat, "status", "failed");
        } else if (strcmp(result, "待处理") == 0) {
            pendingCount++;
            if (strcmp(get_json_string(stat, "status", ""), "failed") != 0) {
                set_string_field(stat, "status", "waiting");
            }
        } else {
            successCount++;
            if (strcmp(get_json_string(stat, "status", ""), "failed") != 0 &&
                strcmp(get_json_string(stat, "status", ""), "waiting") != 0) {
                set_string_field(stat, "status", "completed");
            }
        }
    }

    for (i = total - 1; i >= 0 && cJSON_GetArraySize(recent) < 10; --i) {
        cJSON *item = cJSON_GetArrayItem(records, i);
        cJSON_AddItemToArray(recent, cJSON_Duplicate(item, 1));
    }

    add_trace_checkpoint(
        checkpoints,
        "节点注册",
        get_json_string(node, "registeredAt", "-"),
        "ready",
        "当前推理节点已完成基础纳管。");

    snprintf(detail, sizeof(detail), "累计 %d 次心跳写入。", get_json_int(node, "heartbeatCount", 0));
    add_trace_checkpoint(
        checkpoints,
        "最近心跳",
        get_json_string(node, "lastHeartbeatAt", "-"),
        get_json_int(node, "heartbeatCount", 0) > 0 ? "ready" : "waiting",
        detail);

    snprintf(detail, sizeof(detail), "当前模型基线版本 %s。", get_json_string(node, "configBaselineVersion", DEFAULT_SOFTWARE_VERSION));
    add_trace_checkpoint(
        checkpoints,
        "模型基线",
        get_json_string(node, "configBaselineAt", "-"),
        strlen(get_json_string(node, "configBaselineAt", "")) > 0 ? "ready" : "waiting",
        detail);

    snprintf(detail, sizeof(detail), "验证状态 %s。", get_json_string(node, "validationStatus", "pending"));
    add_trace_checkpoint(
        checkpoints,
        "结果验证",
        get_json_string(node, "lastValidationAt", "-"),
        strcmp(get_json_string(node, "validationStatus", "pending"), "completed") == 0 ? "ready" : "waiting",
        detail);

    snprintf(detail, sizeof(detail), "巡检状态 %s。", get_json_string(node, "patrolStatus", "pending"));
    add_trace_checkpoint(
        checkpoints,
        "链路巡检",
        get_json_string(node, "lastPatrolAt", "-"),
        strcmp(get_json_string(node, "patrolStatus", "pending"), "completed") == 0 ? "ready" : "waiting",
        detail);

    if (latestUpgrade) {
        snprintf(detail, sizeof(detail), "%s", get_json_string(latestUpgrade, "summary", "最近一次升级任务已记录。"));
        add_trace_checkpoint(
            checkpoints,
            "最近升级",
            get_json_string(latestUpgrade, "time", "-"),
            get_json_string(latestUpgrade, "status", "completed"),
            detail);
    } else {
        add_trace_checkpoint(checkpoints, "最近升级", "-", "waiting", "尚未生成升级任务记录。");
    }

    bundleCount = get_directory_file_count("logs/bundles");
    snprintf(detail, sizeof(detail), "共保留 %d 个日志 bundle。", bundleCount);
    add_trace_asset(
        assets,
        "追溯记录文件",
        TRACE_RECORD_FILE,
        file_exists(TRACE_RECORD_FILE) ? "ready" : "missing",
        total > 0 ? "已保存节点事件、分析动作和巡检留痕。" : "追溯文件已创建，等待后续记录写入。");
    add_trace_asset(
        assets,
        "节点状态文件",
        NODE_STATE_FILE,
        file_exists(NODE_STATE_FILE) ? "ready" : "missing",
        "保存节点版本、心跳、基线和验证状态。");
    add_trace_asset(
        assets,
        "升级任务文件",
        UPGRADE_TASK_FILE,
        file_exists(UPGRADE_TASK_FILE) ? "ready" : "missing",
        latestUpgrade ? get_json_string(latestUpgrade, "summary", "已记录升级任务。") : "当前尚未记录升级任务。");
    add_trace_asset(
        assets,
        "日志归档目录",
        "logs/bundles",
        bundleCount > 0 ? "ready" : "waiting",
        latestBundle ? get_json_string(latestBundle, "output", detail) : detail);

    cJSON_AddNumberToObject(summary, "totalCount", total);
    cJSON_AddNumberToObject(summary, "categoryCount", cJSON_GetArraySize(categories));
    cJSON_AddNumberToObject(summary, "successCount", successCount);
    cJSON_AddNumberToObject(summary, "pendingCount", pendingCount);
    cJSON_AddNumberToObject(summary, "failedCount", failedCount);
    cJSON_AddNumberToObject(summary, "taskCount", cJSON_GetArraySize(tasks));
    cJSON_AddNumberToObject(summary, "bundleCount", bundleCount);
    cJSON_AddStringToObject(summary, "currentVersion", get_json_string(node, "softwareVersion", DEFAULT_SOFTWARE_VERSION));
    cJSON_AddStringToObject(summary, "baselineVersion", get_json_string(node, "configBaselineVersion", DEFAULT_SOFTWARE_VERSION));
    cJSON_AddStringToObject(summary, "health",
        failedCount > 0 ? "warning" :
        pendingCount > 0 ? "warning" : "healthy");

    cJSON_AddItemToObject(datas, "summary", summary);
    cJSON_AddItemToObject(datas, "categories", categories);
    cJSON_AddItemToObject(datas, "checkpoints", checkpoints);
    cJSON_AddItemToObject(datas, "recent", recent);
    cJSON_AddItemToObject(datas, "assets", assets);
    cJSON_Delete(records);
    cJSON_Delete(tasks);
    cJSON_Delete(node);
    return datas;
}

static cJSON *ensure_interface_item(cJSON *interfaces, const char *name)
{
    int size = cJSON_GetArraySize(interfaces);
    int i;

    for (i = 0; i < size; ++i) {
        cJSON *item = cJSON_GetArrayItem(interfaces, i);
        if (item && strcmp(get_json_string(item, "name", ""), name) == 0) {
            return item;
        }
    }

    {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "name", name);
        cJSON_AddStringToObject(item, "ipv4", "-");
        cJSON_AddStringToObject(item, "mac", "-");
        cJSON_AddStringToObject(item, "state", "down");
        cJSON_AddItemToArray(interfaces, item);
        return item;
    }
}

static void collect_network_interfaces(cJSON *interfaces, char *primary_ip, size_t primary_size)
{
    struct ifaddrs *ifaddr = NULL;
    struct ifaddrs *ifa = NULL;

    if (primary_size > 0) {
        primary_ip[0] = '\0';
    }

    if (getifaddrs(&ifaddr) != 0) {
        strncpy(primary_ip, "127.0.0.1", primary_size - 1);
        primary_ip[primary_size - 1] = '\0';
        return;
    }

    for (ifa = ifaddr; ifa; ifa = ifa->ifa_next) {
        cJSON *item = NULL;
        char addr_buffer[64] = {0};

        if (!ifa->ifa_addr || !ifa->ifa_name || strcmp(ifa->ifa_name, "lo") == 0) {
            continue;
        }

        item = ensure_interface_item(interfaces, ifa->ifa_name);
        set_string_field(item, "state", (ifa->ifa_flags & IFF_UP) ? "up" : "down");

        if (ifa->ifa_addr->sa_family == AF_INET) {
            struct sockaddr_in *addr = (struct sockaddr_in *) ifa->ifa_addr;
            if (inet_ntop(AF_INET, &addr->sin_addr, addr_buffer, sizeof(addr_buffer))) {
                set_string_field(item, "ipv4", addr_buffer);
                if (primary_ip[0] == '\0') {
                    strncpy(primary_ip, addr_buffer, primary_size - 1);
                    primary_ip[primary_size - 1] = '\0';
                }
            }
        } else if (ifa->ifa_addr->sa_family == AF_PACKET) {
            struct sockaddr_ll *link = (struct sockaddr_ll *) ifa->ifa_addr;
            if (link->sll_halen >= 6) {
                char mac_buffer[32] = {0};
                unsigned char *mac = (unsigned char *) link->sll_addr;
                snprintf(mac_buffer, sizeof(mac_buffer), "%02x:%02x:%02x:%02x:%02x:%02x",
                    mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
                set_string_field(item, "mac", mac_buffer);
            }
        }
    }

    freeifaddrs(ifaddr);

    if (primary_ip[0] == '\0') {
        strncpy(primary_ip, "127.0.0.1", primary_size - 1);
        primary_ip[primary_size - 1] = '\0';
    }
}

static cJSON *build_node_snapshot(cJSON *state)
{
    NodeRuntimeSnapshot snapshot;
    cJSON *datas = cJSON_CreateObject();
    cJSON *node = cJSON_CreateObject();
    cJSON *metrics = cJSON_CreateArray();
    cJSON *interfaces = cJSON_CreateArray();
    char kernel[64] = {0};
    char distro[128] = {0};
    char cpuModel[128] = {0};
    char primary_ip[64] = {0};
    char now_text[64] = {0};
    char load_text[64] = {0};
    struct utsname uts;
    const char *health = NULL;

    memset(&uts, 0, sizeof(uts));
    collect_runtime_snapshot(&snapshot);
    collect_network_interfaces(interfaces, primary_ip, sizeof(primary_ip));
    get_distro_value(distro, sizeof(distro));
    get_cpu_model_value(cpuModel, sizeof(cpuModel));
    get_iso_time(now_text, sizeof(now_text));
    uname(&uts);

    snprintf(kernel, sizeof(kernel), "%s %s", uts.sysname[0] ? uts.sysname : "Linux",
        uts.release[0] ? uts.release : "");
    snprintf(load_text, sizeof(load_text), "%.2f / %.2f / %.2f", snapshot.load1, snapshot.load5, snapshot.load15);
    health = health_status_from_snapshot(&snapshot);

    cJSON_AddStringToObject(node, "nodeId", get_json_string(state, "nodeId", "-"));
    cJSON_AddStringToObject(node, "hostname", get_json_string(state, "hostname", "-"));
    cJSON_AddStringToObject(node, "ip", primary_ip[0] ? primary_ip : get_json_string(state, "ip", "127.0.0.1"));
    cJSON_AddStringToObject(node, "uptime", get_json_string(state, "uptime", "-"));
    cJSON_AddStringToObject(node, "mode", get_json_string(state, "mode", DEFAULT_NODE_MODE));
    cJSON_AddStringToObject(node, "softwareVersion", get_json_string(state, "softwareVersion", DEFAULT_SOFTWARE_VERSION));
    cJSON_AddStringToObject(node, "registeredAt", get_json_string(state, "registeredAt", "-"));
    cJSON_AddStringToObject(node, "updatedAt", get_json_string(state, "updatedAt", "-"));
    cJSON_AddStringToObject(node, "lastHeartbeatAt", get_json_string(state, "lastHeartbeatAt", "-"));
    cJSON_AddNumberToObject(node, "heartbeatCount", get_json_int(state, "heartbeatCount", 0));
    cJSON_AddStringToObject(node, "kernel", kernel);
    cJSON_AddStringToObject(node, "arch", uts.machine[0] ? uts.machine : "-");
    cJSON_AddStringToObject(node, "distro", distro);
    cJSON_AddStringToObject(node, "cpuModel", cpuModel);
    cJSON_AddNumberToObject(node, "cpuCores", (int) sysconf(_SC_NPROCESSORS_ONLN));
    cJSON_AddStringToObject(node, "healthStatus", health);
    cJSON_AddStringToObject(node, "healthSummary", health_summary_from_snapshot(&snapshot));
    cJSON_AddStringToObject(node, "lastCollectedAt", now_text);

    {
        cJSON *resources = cJSON_CreateObject();
        cJSON_AddNumberToObject(resources, "cpuUsage", snapshot.cpuUsage);
        cJSON_AddNumberToObject(resources, "memoryUsage", snapshot.memoryUsage);
        cJSON_AddNumberToObject(resources, "diskUsage", snapshot.diskUsage);
        cJSON_AddStringToObject(resources, "loadAverage", load_text);
        cJSON_AddNumberToObject(resources, "memoryUsedMb", snapshot.memoryUsedMb);
        cJSON_AddNumberToObject(resources, "memoryTotalMb", snapshot.memoryTotalMb);
        cJSON_AddNumberToObject(resources, "diskUsedGb", snapshot.diskUsedGb);
        cJSON_AddNumberToObject(resources, "diskTotalGb", snapshot.diskTotalGb);
        cJSON_AddNumberToObject(resources, "processCount", snapshot.processCount);
        cJSON_AddItemToObject(datas, "resources", resources);
    }

    {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "key", "cpu");
        cJSON_AddStringToObject(item, "label", "CPU");
        cJSON_AddNumberToObject(item, "percent", snapshot.cpuUsage);
        cJSON_AddStringToObject(item, "detail", load_text);
        cJSON_AddItemToArray(metrics, item);
    }
    {
        cJSON *item = cJSON_CreateObject();
        char detail[64] = {0};
        snprintf(detail, sizeof(detail), "%.0f / %.0f MB", snapshot.memoryUsedMb, snapshot.memoryTotalMb);
        cJSON_AddStringToObject(item, "key", "memory");
        cJSON_AddStringToObject(item, "label", "Memory");
        cJSON_AddNumberToObject(item, "percent", snapshot.memoryUsage);
        cJSON_AddStringToObject(item, "detail", detail);
        cJSON_AddItemToArray(metrics, item);
    }
    {
        cJSON *item = cJSON_CreateObject();
        char detail[64] = {0};
        snprintf(detail, sizeof(detail), "%.1f / %.1f GB", snapshot.diskUsedGb, snapshot.diskTotalGb);
        cJSON_AddStringToObject(item, "key", "disk");
        cJSON_AddStringToObject(item, "label", "Disk");
        cJSON_AddNumberToObject(item, "percent", snapshot.diskUsage);
        cJSON_AddStringToObject(item, "detail", detail);
        cJSON_AddItemToArray(metrics, item);
    }
    {
        cJSON *item = cJSON_CreateObject();
        char detail[64] = {0};
        snprintf(detail, sizeof(detail), "running %d processes", snapshot.processCount);
        cJSON_AddStringToObject(item, "key", "process");
        cJSON_AddStringToObject(item, "label", "Process");
        cJSON_AddNumberToObject(item, "percent", snapshot.processCount > 100 ? 100 : snapshot.processCount);
        cJSON_AddStringToObject(item, "detail", detail);
        cJSON_AddItemToArray(metrics, item);
    }

    cJSON_AddItemToObject(datas, "node", node);
    cJSON_AddItemToObject(datas, "metrics", metrics);
    cJSON_AddItemToObject(datas, "interfaces", interfaces);
    return datas;
}

static void add_service_entry(cJSON *services, const char *name, const char *label, const char *status,
    const char *source, const char *detail, int count)
{
    cJSON *item = cJSON_CreateObject();
    char now_text[64] = {0};

    get_iso_time(now_text, sizeof(now_text));
    cJSON_AddStringToObject(item, "name", name);
    cJSON_AddStringToObject(item, "label", label);
    cJSON_AddStringToObject(item, "status", status);
    cJSON_AddStringToObject(item, "source", source);
    cJSON_AddStringToObject(item, "detail", detail);
    cJSON_AddNumberToObject(item, "count", count);
    cJSON_AddStringToObject(item, "observedAt", now_text);
    cJSON_AddItemToArray(services, item);
}

static cJSON *build_log_snapshot(void)
{
    cJSON *datas = cJSON_CreateObject();
    cJSON *summary = cJSON_CreateObject();
    cJSON *recent = cJSON_CreateArray();
    cJSON *issues = cJSON_CreateArray();
    cJSON *sources = cJSON_CreateArray();
    int count = 0;

    cJSON_AddNumberToObject(summary, "totalCount", 0);
    cJSON_AddNumberToObject(summary, "criticalCount", 0);
    cJSON_AddNumberToObject(summary, "errorCount", 0);
    cJSON_AddNumberToObject(summary, "warningCount", 0);
    cJSON_AddNumberToObject(summary, "infoCount", 0);
    cJSON_AddNumberToObject(summary, "debugCount", 0);

    count = collect_command_logs(
        "system-journal",
        "journalctl -n 40 --no-pager 2>/dev/null || tail -n 40 /var/log/syslog 2>/dev/null || tail -n 40 /var/log/messages 2>/dev/null",
        summary, recent, issues);
    append_source_item(
        sources,
        "系统日志",
        "journalctl / /var/log/syslog",
        count > 0 ? "ready" : "missing",
        count,
        count > 0 ? get_json_string(cJSON_GetArrayItem(recent, 0), "level", "info") : "none",
        "用于观察 Linux 节点运行和系统服务事件。");

    count = collect_file_logs("edge-maintain", EDGE_RUNTIME_LOG_FILE, summary, recent, issues);
    append_source_item(
        sources,
        "维护服务日志",
        EDGE_RUNTIME_LOG_FILE,
        file_exists(EDGE_RUNTIME_LOG_FILE) ? "ready" : "missing",
        count,
        count > 0 ? "mixed" : "none",
        "记录本地维护服务启动、接口访问和状态刷新。");

    count = collect_file_logs("edge-agent", EDGE_AGENT_LOG_FILE, summary, recent, issues);
    append_source_item(
        sources,
        "代理日志",
        EDGE_AGENT_LOG_FILE,
        file_exists(EDGE_AGENT_LOG_FILE) ? "ready" : "missing",
        count,
        count > 0 ? "mixed" : "none",
        "预留给日志代理和边云同步代理。");

    count = collect_file_logs("upgrade-maintain", EDGE_UPGRADE_LOG_FILE, summary, recent, issues);
    append_source_item(
        sources,
        "升级维护日志",
        EDGE_UPGRADE_LOG_FILE,
        file_exists(EDGE_UPGRADE_LOG_FILE) ? "ready" : "missing",
        count,
        count > 0 ? "mixed" : "none",
        "记录升级准备、校验与回执过程。");

    cJSON_AddNumberToObject(summary, "sourceCount", cJSON_GetArraySize(sources));
    cJSON_AddNumberToObject(summary, "issueCount", cJSON_GetArraySize(issues));
    cJSON_AddStringToObject(summary, "health",
        cJSON_GetObjectItemCaseSensitive(summary, "criticalCount")->valueint > 0 ? "critical" :
        cJSON_GetObjectItemCaseSensitive(summary, "errorCount")->valueint > 0 ? "warning" : "healthy");

    cJSON_AddItemToObject(datas, "summary", summary);
    cJSON_AddItemToObject(datas, "sources", sources);
    cJSON_AddItemToObject(datas, "issues", issues);
    cJSON_AddItemToObject(datas, "recent", recent);
    return datas;
}

static cJSON *load_or_create_upgrade_tasks(void)
{
    cJSON *tasks = load_json_file(UPGRADE_TASK_FILE);
    if (!tasks || !cJSON_IsArray(tasks)) {
        if (tasks) {
            cJSON_Delete(tasks);
        }
        tasks = cJSON_CreateArray();
        save_json_file(UPGRADE_TASK_FILE, tasks);
    }
    return tasks;
}

static cJSON *load_or_create_case_store(void)
{
    cJSON *store = load_json_file(CASE_STORE_FILE);
    cJSON *cases = NULL;
    if (!store || !cJSON_IsObject(store)) {
        if (store) {
            cJSON_Delete(store);
        }
        store = cJSON_CreateObject();
    }
    if (!cJSON_GetObjectItemCaseSensitive(store, "currentCaseId")) {
        cJSON_AddStringToObject(store, "currentCaseId", "");
    }
    cases = cJSON_GetObjectItemCaseSensitive(store, "cases");
    if (!cases || !cJSON_IsArray(cases)) {
        cJSON_DeleteItemFromObjectCaseSensitive(store, "cases");
        cJSON_AddItemToObject(store, "cases", cJSON_CreateArray());
    }
    save_json_file(CASE_STORE_FILE, store);
    return store;
}

static cJSON *load_or_create_inference_tasks(void)
{
    cJSON *tasks = load_json_file(INFERENCE_TASK_FILE);
    if (!tasks || !cJSON_IsArray(tasks)) {
        if (tasks) {
            cJSON_Delete(tasks);
        }
        tasks = cJSON_CreateArray();
        save_json_file(INFERENCE_TASK_FILE, tasks);
    }
    return tasks;
}

static cJSON *load_or_create_review_records(void)
{
    cJSON *records = load_json_file(REVIEW_RECORD_FILE);
    if (!records || !cJSON_IsArray(records)) {
        if (records) {
            cJSON_Delete(records);
        }
        records = cJSON_CreateArray();
        save_json_file(REVIEW_RECORD_FILE, records);
    }
    return records;
}

static cJSON *load_or_create_runtime_config(void)
{
    cJSON *config = load_json_file(RUNTIME_CONFIG_FILE);
    if (!config || !cJSON_IsObject(config)) {
        if (config) {
            cJSON_Delete(config);
        }
        config = cJSON_CreateObject();
    }
    ensure_profile_string(config, "inferenceCommand", "", NULL);
    ensure_profile_string(config, "workDir", ".", NULL);
    ensure_profile_string(config, "outputRoot", "output", NULL);
    if (!cJSON_GetObjectItemCaseSensitive(config, "timeoutSec")) {
        cJSON_AddNumberToObject(config, "timeoutSec", 60);
    }
    image_processor_ensure_runtime_config(config);
    save_json_file(RUNTIME_CONFIG_FILE, config);
    return config;
}

static cJSON *get_case_array(cJSON *store)
{
    return cJSON_GetObjectItemCaseSensitive(store, "cases");
}

static cJSON *find_case_by_id(cJSON *cases, const char *case_id)
{
    int i;
    for (i = 0; i < cJSON_GetArraySize(cases); ++i) {
        cJSON *item = cJSON_GetArrayItem(cases, i);
        if (strcmp(get_json_string(item, "caseId", ""), case_id ? case_id : "") == 0) {
            return item;
        }
    }
    return NULL;
}

static cJSON *find_current_case(cJSON *store, const char *case_id)
{
    cJSON *cases = get_case_array(store);
    const char *current = case_id && *case_id ? case_id : get_json_string(store, "currentCaseId", "");
    if (!cases || !cJSON_IsArray(cases)) {
        return NULL;
    }
    if (current && *current) {
        cJSON *found = find_case_by_id(cases, current);
        if (found) {
            return found;
        }
    }
    if (cJSON_GetArraySize(cases) > 0) {
        return cJSON_GetArrayItem(cases, cJSON_GetArraySize(cases) - 1);
    }
    return NULL;
}

static int remove_items_by_case_id(cJSON *array, const char *field_name, const char *case_id)
{
    int i;
    int removed = 0;

    if (!array || !cJSON_IsArray(array) || !field_name || !*field_name || !case_id || !*case_id) {
        return 0;
    }

    for (i = cJSON_GetArraySize(array) - 1; i >= 0; --i) {
        cJSON *item = cJSON_GetArrayItem(array, i);
        if (strcmp(get_json_string(item, field_name, ""), case_id) == 0) {
            cJSON_DeleteItemFromArray(array, i);
            removed++;
        }
    }
    return removed;
}

static void set_current_case_to_latest(cJSON *store)
{
    cJSON *cases = get_case_array(store);

    if (cases && cJSON_IsArray(cases) && cJSON_GetArraySize(cases) > 0) {
        cJSON *latest = cJSON_GetArrayItem(cases, cJSON_GetArraySize(cases) - 1);
        set_string_field(store, "currentCaseId", get_json_string(latest, "caseId", ""));
    } else {
        set_string_field(store, "currentCaseId", "");
    }
}

static cJSON *find_case_by_identity(cJSON *cases, const char *case_name, const char *patient_id)
{
    int i;
    for (i = cJSON_GetArraySize(cases) - 1; i >= 0; --i) {
        cJSON *item = cJSON_GetArrayItem(cases, i);
        if (strcmp(get_json_string(item, "caseName", ""), case_name ? case_name : "") == 0 &&
            strcmp(get_json_string(item, "patientId", ""), patient_id ? patient_id : "") == 0 &&
            strcmp(get_json_string(item, "resultStatus", "waiting"), "ready") != 0) {
            return item;
        }
    }
    return NULL;
}

static void get_case_paths(const char *case_id, char *case_dir, size_t case_dir_size,
    char *input_dir, size_t input_dir_size, char *output_dir, size_t output_dir_size);

static int modality_index_from_name(const char *modality, const char *client_filename)
{
    int i;
    const char *names[] = { "T1", "T1C", "T2", "FLAIR" };
    if (modality && *modality) {
        for (i = 0; i < 4; ++i) {
            if (strcasecmp(modality, names[i]) == 0) {
                return i;
            }
        }
    }
    if (client_filename && *client_filename) {
        char lower[128];
        size_t j;
        strncpy(lower, client_filename, sizeof(lower) - 1);
        lower[sizeof(lower) - 1] = '\0';
        for (j = 0; j < strlen(lower); ++j) lower[j] = (char) tolower(lower[j]);
        if (strstr(lower, "t1c")) return 1;
        if (strstr(lower, "flair")) return 3;
        if (strstr(lower, "t2")) return 2;
        if (strstr(lower, "t1")) return 0;
    }
    return -1;
}

static int save_case_modality_upload(cJSON *modalities, const char *input_dir,
    const char *modality_name, WebsUpload *up)
{
    cJSON *item = NULL;
    const char *ext = NULL;
    char target_path[MAX_PATH_TEXT];
    char file_name[128];
    int width = 0;
    int height = 0;

    if (!modalities || !input_dir || !modality_name || !up || !up->filename || !up->clientFilename) {
        return -1;
    }

    item = cJSON_GetObjectItemCaseSensitive(modalities, modality_name);
    if (!item) {
        return -1;
    }

    ext = strrchr(up->clientFilename, '.');
    snprintf(file_name, sizeof(file_name), "%s%s", modality_name, ext ? ext : ".png");
    join_path2(target_path, sizeof(target_path), input_dir, file_name);

    if (copy_file_simple(up->filename, target_path) == 0) {
        get_image_size(target_path, &width, &height);
        set_string_field(item, "fileName", file_name);
        set_string_field(item, "clientFilename", up->clientFilename);
        set_string_field(item, "path", target_path);
        set_string_field(item, "status", "ready");
        cJSON_DeleteItemFromObjectCaseSensitive(item, "width");
        cJSON_DeleteItemFromObjectCaseSensitive(item, "height");
        cJSON_AddNumberToObject(item, "width", width);
        cJSON_AddNumberToObject(item, "height", height);
        return 0;
    }

    set_string_field(item, "fileName", "");
    set_string_field(item, "status", "failed");
    return -1;
}

static void attach_case_input_preview_urls(cJSON *modalities, const char *case_id)
{
    const char *keys[] = { "T1", "T1C", "T2", "FLAIR" };
    int i;

    if (!modalities || !case_id || !*case_id) {
        return;
    }

    for (i = 0; i < 4; ++i) {
        cJSON *item = cJSON_GetObjectItemCaseSensitive(modalities, keys[i]);
        const char *file_name = item ? get_json_string(item, "fileName", "") : "";
        char preview_url[256];
        char input_dir[MAX_PATH_TEXT];
        char path[MAX_PATH_TEXT];
        char output_dir[MAX_PATH_TEXT];
        char case_dir[MAX_PATH_TEXT];

        if (!item) {
            continue;
        }

        cJSON_DeleteItemFromObjectCaseSensitive(item, "previewUrl");
        if (!file_name || !*file_name) {
            cJSON_AddStringToObject(item, "previewUrl", "");
            continue;
        }

        snprintf(preview_url, sizeof(preview_url), "/action/caseAsset?caseId=%s&scope=input&file=%s", case_id, file_name);
        get_case_paths(case_id, case_dir, sizeof(case_dir), input_dir, sizeof(input_dir), output_dir, sizeof(output_dir));
        join_path2(path, sizeof(path), input_dir, file_name);
        cJSON_AddStringToObject(item, "previewUrl", file_exists(path) ? preview_url : "");
    }
}

static void add_case_index_item(cJSON *store, cJSON *item)
{
    cJSON *cases = get_case_array(store);
    if (!cases) {
        cases = cJSON_CreateArray();
        cJSON_AddItemToObject(store, "cases", cases);
    }
    cJSON_AddItemToArray(cases, item);
    if (cJSON_GetArraySize(cases) > 30) {
        cJSON_DeleteItemFromArray(cases, 0);
    }
    set_string_field(store, "currentCaseId", get_json_string(item, "caseId", ""));
}

static cJSON *append_inference_task_record(const char *case_id, const char *status, const char *summary, const char *output)
{
    cJSON *tasks = load_or_create_inference_tasks();
    cJSON *item = cJSON_CreateObject();
    cJSON *copy = NULL;
    char now_text[64] = {0};
    char task_id[64] = {0};
    time_t now = time(NULL);
    get_iso_time(now_text, sizeof(now_text));
    snprintf(task_id, sizeof(task_id), "infer-%ld-%d-%d", (long) now, getpid(), cJSON_GetArraySize(tasks) + 1);
    cJSON_AddStringToObject(item, "id", task_id);
    cJSON_AddStringToObject(item, "caseId", case_id ? case_id : "");
    cJSON_AddStringToObject(item, "time", now_text);
    cJSON_AddStringToObject(item, "status", status ? status : "waiting");
    cJSON_AddStringToObject(item, "summary", summary ? summary : "");
    cJSON_AddStringToObject(item, "output", output ? output : "");
    cJSON_AddItemToArray(tasks, item);
    while (cJSON_GetArraySize(tasks) > 30) {
        cJSON_DeleteItemFromArray(tasks, 0);
    }
    save_json_file(INFERENCE_TASK_FILE, tasks);
    copy = cJSON_Duplicate(item, 1);
    cJSON_Delete(tasks);
    return copy;
}

static cJSON *append_review_record(const char *case_id, const char *status, const char *note)
{
    cJSON *records = load_or_create_review_records();
    cJSON *item = cJSON_CreateObject();
    cJSON *copy = NULL;
    char now_text[64] = {0};
    get_iso_time(now_text, sizeof(now_text));
    cJSON_AddStringToObject(item, "caseId", case_id ? case_id : "");
    cJSON_AddStringToObject(item, "status", status ? status : "pending");
    cJSON_AddStringToObject(item, "note", note ? note : "");
    cJSON_AddStringToObject(item, "time", now_text);
    cJSON_AddItemToArray(records, item);
    while (cJSON_GetArraySize(records) > 50) {
        cJSON_DeleteItemFromArray(records, 0);
    }
    save_json_file(REVIEW_RECORD_FILE, records);
    copy = cJSON_Duplicate(item, 1);
    cJSON_Delete(records);
    return copy;
}

static cJSON *load_case_meta(const char *case_id)
{
    char meta_path[MAX_PATH_TEXT];
    join_path3(meta_path, sizeof(meta_path), CASE_ROOT_DIR, case_id, "meta.json");
    return load_json_file(meta_path);
}

static void save_case_meta(const char *case_id, cJSON *meta)
{
    char meta_path[MAX_PATH_TEXT];
    join_path3(meta_path, sizeof(meta_path), CASE_ROOT_DIR, case_id, "meta.json");
    save_json_file(meta_path, meta);
}

static void get_case_paths(const char *case_id, char *case_dir, size_t case_dir_size,
    char *input_dir, size_t input_dir_size, char *output_dir, size_t output_dir_size)
{
    join_path2(case_dir, case_dir_size, CASE_ROOT_DIR, case_id);
    join_path3(input_dir, input_dir_size, CASE_ROOT_DIR, case_id, "input");
    join_path3(output_dir, output_dir_size, CASE_ROOT_DIR, case_id, "output");
}

static int case_has_complete_modalities(cJSON *meta)
{
    cJSON *modalities = cJSON_GetObjectItemCaseSensitive(meta, "modalities");
    const char *keys[] = { "T1", "T1C", "T2", "FLAIR" };
    int i;
    if (!modalities || !cJSON_IsObject(modalities)) {
        return 0;
    }
    for (i = 0; i < 4; ++i) {
        cJSON *item = cJSON_GetObjectItemCaseSensitive(modalities, keys[i]);
        if (!item || !cJSON_IsObject(item) || !get_json_string(item, "fileName", "")[0]) {
            return 0;
        }
    }
    return 1;
}

static cJSON *build_case_summary_payload(const char *requested_case_id)
{
    cJSON *datas = cJSON_CreateObject();
    cJSON *store = load_or_create_case_store();
    cJSON *cases = get_case_array(store);
    cJSON *current = find_current_case(store, requested_case_id);
    cJSON *list = cJSON_CreateArray();
    cJSON *current_copy = NULL;
    int i;

    for (i = 0; cases && i < cJSON_GetArraySize(cases); ++i) {
        cJSON *src = cJSON_GetArrayItem(cases, i);
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "caseId", get_json_string(src, "caseId", ""));
        cJSON_AddStringToObject(item, "caseName", get_json_string(src, "caseName", ""));
        cJSON_AddStringToObject(item, "patientId", get_json_string(src, "patientId", ""));
        cJSON_AddStringToObject(item, "createdAt", get_json_string(src, "createdAt", ""));
        cJSON_AddStringToObject(item, "uploadStatus", get_json_string(src, "uploadStatus", "waiting"));
        cJSON_AddStringToObject(item, "preprocessStatus", get_json_string(src, "preprocessStatus", "waiting"));
        cJSON_AddStringToObject(item, "inferenceStatus", get_json_string(src, "inferenceStatus", "waiting"));
        cJSON_AddStringToObject(item, "resultStatus", get_json_string(src, "resultStatus", "waiting"));
        cJSON_AddStringToObject(item, "reviewStatus", get_json_string(src, "reviewStatus", "pending"));
        cJSON_AddNumberToObject(item, "modalitiesReady", get_json_int(src, "modalitiesReady", 0));
        cJSON_AddItemToArray(list, item);
    }

    cJSON_AddItemToObject(datas, "cases", list);
    cJSON_AddStringToObject(datas, "currentCaseId", current ? get_json_string(current, "caseId", "") : "");
    if (current) {
        cJSON *meta = load_case_meta(get_json_string(current, "caseId", ""));
        current_copy = cJSON_Duplicate(current, 1);
        if (meta) {
            cJSON *modalities = cJSON_DetachItemFromObject(meta, "modalities");
            if (modalities) {
                attach_case_input_preview_urls(modalities, get_json_string(current, "caseId", ""));
                cJSON_AddItemToObject(current_copy, "modalities", modalities);
            }
            cJSON_Delete(meta);
        }
        cJSON_AddItemToObject(datas, "currentCase", current_copy);
    } else {
        cJSON_AddItemToObject(datas, "currentCase", cJSON_CreateNull());
    }
    cJSON_Delete(store);
    return datas;
}

static int verify_output_contract(const char *output_dir, cJSON **metrics_out)
{
    char path[MAX_PATH_TEXT];
    cJSON *metrics = NULL;

    join_path2(path, sizeof(path), output_dir, "metrics.json");
    metrics = load_json_file(path);
    if (!metrics || !cJSON_IsObject(metrics)) {
        if (metrics) {
            cJSON_Delete(metrics);
        }
        return -1;
    }
    if (!cJSON_GetObjectItemCaseSensitive(metrics, "enhancing_tumor_volume") ||
        !cJSON_GetObjectItemCaseSensitive(metrics, "edema_volume") ||
        !cJSON_GetObjectItemCaseSensitive(metrics, "necrotic_core_volume") ||
        !cJSON_GetObjectItemCaseSensitive(metrics, "total_tumor_volume") ||
        !cJSON_GetObjectItemCaseSensitive(metrics, "max_diameter") ||
        !cJSON_GetObjectItemCaseSensitive(metrics, "boundary_irregularity")) {
        cJSON_Delete(metrics);
        return -1;
    }
    *metrics_out = metrics;
    return 0;
}

static int delete_path_recursive(const char *path)
{
    char quoted[MAX_PATH_TEXT * 2];
    char command[MAX_PATH_TEXT * 2 + 32];

    if (!path || !*path) {
        return -1;
    }
    shell_quote(path, quoted, sizeof(quoted));
    snprintf(command, sizeof(command), "rm -rf %s", quoted);
    return system(command);
}

static void reset_json_array_file(const char *path)
{
    cJSON *root = cJSON_CreateArray();
    save_json_file(path, root);
    cJSON_Delete(root);
}

static void update_case_status(const char *case_id, const char *field, const char *value)
{
    cJSON *store = load_or_create_case_store();
    cJSON *item = find_current_case(store, case_id);
    if (item) {
        set_string_field(item, field, value);
        save_json_file(CASE_STORE_FILE, store);
    }
    cJSON_Delete(store);
}

static void update_case_modalities_ready(const char *case_id, int ready_count)
{
    cJSON *store = load_or_create_case_store();
    cJSON *item = find_current_case(store, case_id);
    if (item) {
        set_number_field(item, "modalitiesReady", ready_count);
        save_json_file(CASE_STORE_FILE, store);
    }
    cJSON_Delete(store);
}

static void build_runtime_output_dir(cJSON *config, const char *case_id, char *buffer, size_t size)
{
    const char *output_root = get_json_string(config, "outputRoot", "output");
    if (output_root[0] == '/') {
        snprintf(buffer, size, "%s/%s", output_root, case_id);
    } else {
        join_path3(buffer, size, CASE_ROOT_DIR, case_id, output_root);
    }
}

static void format_inference_command(cJSON *config, const char *case_id, const char *input_dir, const char *output_dir,
    char *command, size_t size)
{
    char templ[MAX_OUTPUT_TEXT];
    char work_dir[MAX_PATH_TEXT];
    char script[MAX_OUTPUT_TEXT];
    char script_quoted[MAX_OUTPUT_TEXT * 2];
    const char *raw = get_json_string(config, "inferenceCommand", "");
    strncpy(templ, raw, sizeof(templ) - 1);
    templ[sizeof(templ) - 1] = '\0';
    replace_text_token(templ, "{case_id}", case_id, script, sizeof(script));
    replace_text_token(script, "{input_dir}", input_dir, templ, sizeof(templ));
    replace_text_token(templ, "{output_dir}", output_dir, script, sizeof(script));
    strncpy(work_dir, get_json_string(config, "workDir", "."), sizeof(work_dir) - 1);
    work_dir[sizeof(work_dir) - 1] = '\0';
    if (!work_dir[0]) {
        strncpy(work_dir, ".", sizeof(work_dir) - 1);
    }
    snprintf(templ, sizeof(templ),
        "cd \"%s\" && export CASE_ID=\"%s\" CASE_INPUT_DIR=\"%s\" CASE_OUTPUT_DIR=\"%s\" && %s",
        work_dir, case_id, input_dir, output_dir, script);
    shell_quote(templ, script_quoted, sizeof(script_quoted));
    snprintf(command, size,
        "timeout %ds sh -lc %s 2>&1",
        get_json_int(config, "timeoutSec", 60), script_quoted);
}

static const char *guess_content_type(const char *path)
{
    const char *ext = strrchr(path ? path : "", '.');
    if (!ext) {
        return "application/octet-stream";
    }
    if (strcasecmp(ext, ".png") == 0) {
        return "image/png";
    }
    if (strcasecmp(ext, ".jpg") == 0 || strcasecmp(ext, ".jpeg") == 0) {
        return "image/jpeg";
    }
    if (strcasecmp(ext, ".json") == 0) {
        return "application/json";
    }
    if (strcasecmp(ext, ".txt") == 0) {
        return "text/plain; charset=utf-8";
    }
    if (strcasecmp(ext, ".docx") == 0) {
        return "application/vnd.openxmlformats-officedocument.wordprocessingml.document";
    }
    if (strcasecmp(ext, ".npz") == 0) {
        return "application/octet-stream";
    }
    return "application/octet-stream";
}

static int stream_file_response(Webs *wp, const char *path, const char *download_name)
{
    FILE *fp = NULL;
    struct stat st;
    char buffer[8192];
    char disposition[256];
    size_t bytes = 0;

    if (!path || stat(path, &st) != 0) {
        return -1;
    }

    fp = fopen(path, "rb");
    if (!fp) {
        return -1;
    }

    snprintf(disposition, sizeof(disposition), "attachment; filename=\"%s\"",
        download_name && *download_name ? download_name : "download.bin");
    websSetStatus(wp, 200);
    websWriteHeaders(wp, st.st_size, 0);
    websWriteHeader(wp, "Content-Type", guess_content_type(path));
    websWriteHeader(wp, "Content-Disposition", disposition);
    websWriteEndHeaders(wp);
    while ((bytes = fread(buffer, 1, sizeof(buffer), fp)) > 0) {
        websWriteBlock(wp, buffer, bytes);
    }
    fclose(fp);
    websDone(wp);
    return 0;
}

static cJSON *find_latest_review_for_case(cJSON *reviews, const char *case_id)
{
    int i;
    if (!reviews || !cJSON_IsArray(reviews) || !case_id || !*case_id) {
        return NULL;
    }
    for (i = cJSON_GetArraySize(reviews) - 1; i >= 0; --i) {
        cJSON *item = cJSON_GetArrayItem(reviews, i);
        if (strcmp(get_json_string(item, "caseId", ""), case_id) == 0) {
            return item;
        }
    }
    return NULL;
}

static void build_report_summary_text(cJSON *metrics, cJSON *review, char *buffer, size_t size)
{
    char m1[64], m2[64], m3[64], m4[64], m5[64], m6[64];

    snprintf(buffer, size,
        "增强区体积: %s\n水肿区体积: %s\n坏死核心体积: %s\n总体积: %s\n最大径: %s\n边界不规则度: %s\n审核状态: %s\n审核备注: %s",
        get_json_scalar_text(metrics, "enhancing_tumor_volume", m1, sizeof(m1), "-"),
        get_json_scalar_text(metrics, "edema_volume", m2, sizeof(m2), "-"),
        get_json_scalar_text(metrics, "necrotic_core_volume", m3, sizeof(m3), "-"),
        get_json_scalar_text(metrics, "total_tumor_volume", m4, sizeof(m4), "-"),
        get_json_scalar_text(metrics, "max_diameter", m5, sizeof(m5), "-"),
        get_json_scalar_text(metrics, "boundary_irregularity", m6, sizeof(m6), "-"),
        get_json_string(review, "status", "pending"),
        get_json_string(review, "note", ""));
    image_processor_append_report_metadata(metrics, buffer, size);
}

static void build_report_views_payload(const char *case_id, cJSON *meta,
    const char *input_dir, const char *output_dir, cJSON *views)
{
    const char *view_names[] = {"axial", "coronal", "sagittal"};
    const char *view_labels[] = {"轴状面", "冠状面", "矢状面"};
    const char *origin_modalities[] = {"T1", "T1C", "T2"};
    cJSON *modalities = cJSON_GetObjectItemCaseSensitive(meta, "modalities");
    char views_path[MAX_PATH_TEXT];
    int i;

    join_path2(views_path, sizeof(views_path), output_dir, "views.json");
    if (file_exists(views_path)) {
        cJSON *saved_views = load_json_file(views_path);
        if (saved_views && cJSON_IsArray(saved_views)) {
            for (i = 0; i < cJSON_GetArraySize(saved_views); ++i) {
                cJSON *src = cJSON_GetArrayItem(saved_views, i);
                if (src) {
                    cJSON_AddItemToArray(views, cJSON_Duplicate(src, 1));
                }
            }
            cJSON_Delete(saved_views);
            return;
        }
        if (saved_views) {
            cJSON_Delete(saved_views);
        }
    }

    for (i = 0; i < 3; ++i) {
        cJSON *view = cJSON_CreateObject();
        cJSON *origin_item = modalities ? cJSON_GetObjectItemCaseSensitive(modalities, origin_modalities[i]) : NULL;
        const char *origin_file = origin_item ? get_json_string(origin_item, "fileName", "") : "";
        char mask_file[64];
        char origin_path[MAX_PATH_TEXT];
        char mask_path[MAX_PATH_TEXT];
        char origin_url[MAX_PATH_TEXT];
        char mask_url[MAX_PATH_TEXT];
        int origin_ready = 0;
        int mask_ready = 0;

        snprintf(mask_file, sizeof(mask_file), "%s_mask.png", view_names[i]);
        origin_path[0] = '\0';
        mask_path[0] = '\0';
        origin_url[0] = '\0';
        mask_url[0] = '\0';
        if (origin_file && *origin_file) {
            join_path2(origin_path, sizeof(origin_path), input_dir, origin_file);
            origin_ready = file_exists(origin_path);
            snprintf(origin_url, sizeof(origin_url),
                "/action/caseAsset?caseId=%s&scope=input&file=%s", case_id, origin_file);
        }
        join_path2(mask_path, sizeof(mask_path), output_dir, mask_file);
        mask_ready = file_exists(mask_path);
        if (mask_ready) {
            snprintf(mask_url, sizeof(mask_url),
                "/action/caseAsset?caseId=%s&scope=output&file=%s", case_id, mask_file);
        }

        cJSON_AddStringToObject(view, "name", view_names[i]);
        cJSON_AddStringToObject(view, "label", view_labels[i]);
        cJSON_AddStringToObject(view, "status", (origin_ready && mask_ready) ? "ready" : "waiting");
        cJSON_AddStringToObject(view, "originFile", origin_file && *origin_file ? origin_file : "");
        cJSON_AddStringToObject(view, "maskFile", mask_file);
        cJSON_AddStringToObject(view, "originPath", origin_ready ? origin_path : "");
        cJSON_AddStringToObject(view, "maskPath", mask_ready ? mask_path : "");
        cJSON_AddStringToObject(view, "originUrl", origin_ready ? origin_url : "");
        cJSON_AddStringToObject(view, "maskUrl", mask_ready ? mask_url : "");
        cJSON_AddItemToArray(views, view);
    }
}

static int build_report_payload(cJSON *current, cJSON *reviews, cJSON **payload_out,
    char *error, size_t error_size)
{
    cJSON *payload = NULL;
    cJSON *case_data = NULL;
    cJSON *config = NULL;
    cJSON *meta = NULL;
    cJSON *metrics = NULL;
    cJSON *review_copy = NULL;
    cJSON *views = NULL;
    cJSON *latest_review = NULL;
    const char *case_id = current ? get_json_string(current, "caseId", "") : "";
    char case_id_text[128];
    char case_dir[MAX_PATH_TEXT];
    char input_dir[MAX_PATH_TEXT];
    char output_dir[MAX_PATH_TEXT];
    char generated_at[64];
    char summary_text[MAX_REPORT_TEXT_SIZE];

    if (payload_out) {
        *payload_out = NULL;
    }
    if (!current || !case_id || !*case_id) {
        snprintf(error, error_size, "当前还没有病例。");
        return -1;
    }

    strncpy(case_id_text, case_id, sizeof(case_id_text) - 1);
    case_id_text[sizeof(case_id_text) - 1] = '\0';
    get_case_paths(case_id_text, case_dir, sizeof(case_dir), input_dir, sizeof(input_dir), output_dir, sizeof(output_dir));
    config = load_or_create_runtime_config();
    build_runtime_output_dir(config, case_id_text, output_dir, sizeof(output_dir));
    cJSON_Delete(config);
    config = NULL;

    meta = load_case_meta(case_id_text);
    if (!meta) {
        snprintf(error, error_size, "当前病例缺少病例元数据。");
        goto fail;
    }
    if (verify_output_contract(output_dir, &metrics) != 0) {
        snprintf(error, error_size, "当前病例尚未生成有效的 metrics.json。");
        goto fail;
    }

    payload = cJSON_CreateObject();
    case_data = cJSON_CreateObject();
    views = cJSON_CreateArray();
    latest_review = find_latest_review_for_case(reviews, case_id_text);
    review_copy = latest_review ? cJSON_Duplicate(latest_review, 1) : cJSON_CreateNull();
    summary_text[0] = '\0';
    generated_at[0] = '\0';

    cJSON_AddStringToObject(case_data, "caseId", case_id_text);
    cJSON_AddStringToObject(case_data, "caseName", get_json_string(current, "caseName", ""));
    cJSON_AddStringToObject(case_data, "patientId", get_json_string(current, "patientId", ""));
    cJSON_AddStringToObject(case_data, "createdAt", get_json_string(current, "createdAt", ""));
    cJSON_AddStringToObject(case_data, "uploadStatus", get_json_string(current, "uploadStatus", "waiting"));
    cJSON_AddStringToObject(case_data, "preprocessStatus", get_json_string(current, "preprocessStatus", "waiting"));
    cJSON_AddStringToObject(case_data, "inferenceStatus", get_json_string(current, "inferenceStatus", "waiting"));
    cJSON_AddStringToObject(case_data, "resultStatus", get_json_string(current, "resultStatus", "waiting"));
    cJSON_AddStringToObject(case_data, "reviewStatus", get_json_string(current, "reviewStatus", "pending"));

    build_report_summary_text(metrics, latest_review, summary_text, sizeof(summary_text));
    build_report_views_payload(case_id_text, meta, input_dir, output_dir, views);
    get_iso_time(generated_at, sizeof(generated_at));

    cJSON_AddStringToObject(payload, "caseId", case_id_text);
    cJSON_AddItemToObject(payload, "case", case_data);
    case_data = NULL;
    cJSON_AddItemToObject(payload, "metrics", metrics);
    metrics = NULL;
    cJSON_AddItemToObject(payload, "review", review_copy);
    review_copy = NULL;
    cJSON_AddItemToObject(payload, "views", views);
    views = NULL;
    cJSON_AddStringToObject(payload, "summaryText", summary_text);
    cJSON_AddStringToObject(payload, "exportText", summary_text);
    cJSON_AddStringToObject(payload, "generatedAt", generated_at);
    cJSON_AddStringToObject(payload, "summary", "已读取量化分析与报告摘要。");

    cJSON_Delete(meta);
    if (payload_out) {
        *payload_out = payload;
    }
    return 0;

fail:
    if (payload) cJSON_Delete(payload);
    if (case_data) cJSON_Delete(case_data);
    if (metrics) cJSON_Delete(metrics);
    if (review_copy) cJSON_Delete(review_copy);
    if (views) cJSON_Delete(views);
    if (meta) cJSON_Delete(meta);
    if (config) cJSON_Delete(config);
    return -1;
}

static void get_report_export_paths(const char *case_id, char *export_dir, size_t export_dir_size,
    char *json_path, size_t json_path_size, char *txt_path, size_t txt_path_size,
    char *docx_path, size_t docx_path_size)
{
    char case_dir[MAX_PATH_TEXT];
    char input_dir[MAX_PATH_TEXT];
    char output_dir[MAX_PATH_TEXT];

    get_case_paths(case_id, case_dir, sizeof(case_dir), input_dir, sizeof(input_dir), output_dir, sizeof(output_dir));
    join_path2(export_dir, export_dir_size, case_dir, "exports");
    snprintf(json_path, json_path_size, "%s/diagnosis-report_%s.json", export_dir, case_id);
    snprintf(txt_path, txt_path_size, "%s/diagnosis-report_%s.txt", export_dir, case_id);
    snprintf(docx_path, docx_path_size, "%s/diagnosis-report_%s.docx", export_dir, case_id);
}

static int write_report_text_file(const char *path, cJSON *payload)
{
    cJSON *case_data = cJSON_GetObjectItemCaseSensitive(payload, "case");
    cJSON *metrics = cJSON_GetObjectItemCaseSensitive(payload, "metrics");
    cJSON *review = cJSON_GetObjectItemCaseSensitive(payload, "review");
    cJSON *views = cJSON_GetObjectItemCaseSensitive(payload, "views");
    char text[MAX_REPORT_TEXT_SIZE];
    char m1[64], m2[64], m3[64], m4[64], m5[64], m6[64];
    int i;

    text[0] = '\0';
    append_bufferf(text, sizeof(text), "跨模态医学影像分割诊断报告\n");
    append_bufferf(text, sizeof(text), "导出时间: %s\n\n", get_json_string(payload, "generatedAt", "-"));

    append_bufferf(text, sizeof(text), "[病例信息]\n");
    append_bufferf(text, sizeof(text), "caseId: %s\n", get_json_string(case_data, "caseId", "-"));
    append_bufferf(text, sizeof(text), "caseName: %s\n", get_json_string(case_data, "caseName", "-"));
    append_bufferf(text, sizeof(text), "patientId: %s\n", get_json_string(case_data, "patientId", "-"));
    append_bufferf(text, sizeof(text), "createdAt: %s\n\n", get_json_string(case_data, "createdAt", "-"));

    append_bufferf(text, sizeof(text), "[量化指标]\n");
    append_bufferf(text, sizeof(text), "增强区体积: %s\n", get_json_scalar_text(metrics, "enhancing_tumor_volume", m1, sizeof(m1), "-"));
    append_bufferf(text, sizeof(text), "水肿区体积: %s\n", get_json_scalar_text(metrics, "edema_volume", m2, sizeof(m2), "-"));
    append_bufferf(text, sizeof(text), "坏死核心体积: %s\n", get_json_scalar_text(metrics, "necrotic_core_volume", m3, sizeof(m3), "-"));
    append_bufferf(text, sizeof(text), "总体积: %s\n", get_json_scalar_text(metrics, "total_tumor_volume", m4, sizeof(m4), "-"));
    append_bufferf(text, sizeof(text), "最大径: %s\n", get_json_scalar_text(metrics, "max_diameter", m5, sizeof(m5), "-"));
    append_bufferf(text, sizeof(text), "边界不规则度: %s\n\n", get_json_scalar_text(metrics, "boundary_irregularity", m6, sizeof(m6), "-"));

    append_bufferf(text, sizeof(text), "[审核信息]\n");
    append_bufferf(text, sizeof(text), "状态: %s\n", get_json_string(review, "status", "pending"));
    append_bufferf(text, sizeof(text), "时间: %s\n", get_json_string(review, "time", "-"));
    append_bufferf(text, sizeof(text), "备注: %s\n\n", get_json_string(review, "note", ""));

    append_bufferf(text, sizeof(text), "[报告摘要]\n%s\n\n", get_json_string(payload, "summaryText", ""));
    append_bufferf(text, sizeof(text), "[图像结果]\n");
    for (i = 0; views && i < cJSON_GetArraySize(views); ++i) {
        cJSON *view = cJSON_GetArrayItem(views, i);
        append_bufferf(text, sizeof(text), "%s: 原图=%s, 结果图=%s\n",
            get_json_string(view, "label", get_json_string(view, "name", "-")),
            get_json_string(view, "originFile", "-"),
            get_json_string(view, "maskFile", "-"));
    }

    return save_text_file(path, text);
}

static int run_report_docx_export(const char *json_path, const char *docx_path, char *output, size_t output_size)
{
    char script_q[MAX_PATH_TEXT * 2];
    char json_q[MAX_PATH_TEXT * 2];
    char docx_q[MAX_PATH_TEXT * 2];
    char command[MAX_OUTPUT_TEXT];
    int exit_code = -1;

    shell_quote(REPORT_EXPORT_SCRIPT, script_q, sizeof(script_q));
    shell_quote(json_path, json_q, sizeof(json_q));
    shell_quote(docx_path, docx_q, sizeof(docx_q));
    snprintf(command, sizeof(command), "python3 %s %s %s 2>&1", script_q, json_q, docx_q);
    if (run_command_with_status(command, output, output_size, &exit_code) != 0) {
        return -1;
    }
    return exit_code == 0 ? 0 : -1;
}

static cJSON *append_upgrade_task_record(const char *channel, const char *action, const char *target,
    const char *status, const char *summary, const char *output)
{
    cJSON *tasks = load_or_create_upgrade_tasks();
    cJSON *item = cJSON_CreateObject();
    cJSON *copy = NULL;
    char now_text[64] = {0};
    char task_id[64] = {0};
    time_t now = time(NULL);

    get_iso_time(now_text, sizeof(now_text));
    snprintf(task_id, sizeof(task_id), "task-%ld-%d-%d", (long) now, getpid(), cJSON_GetArraySize(tasks) + 1);

    cJSON_AddStringToObject(item, "id", task_id);
    cJSON_AddStringToObject(item, "time", now_text);
    cJSON_AddStringToObject(item, "channel", channel);
    cJSON_AddStringToObject(item, "action", action);
    cJSON_AddStringToObject(item, "target", target ? target : "-");
    cJSON_AddStringToObject(item, "status", status);
    cJSON_AddStringToObject(item, "summary", summary ? summary : "");
    cJSON_AddStringToObject(item, "output", output ? output : "");
    cJSON_AddItemToArray(tasks, item);

    while (cJSON_GetArraySize(tasks) > 30) {
        cJSON_DeleteItemFromArray(tasks, 0);
    }

    save_json_file(UPGRADE_TASK_FILE, tasks);
    copy = cJSON_Duplicate(item, 1);
    cJSON_Delete(tasks);
    return copy;
}

static cJSON *build_upgrade_snapshot(void)
{
    cJSON *datas = cJSON_CreateObject();
    cJSON *channels = cJSON_CreateArray();
    cJSON *tasks = load_or_create_upgrade_tasks();
    cJSON *summary = cJSON_CreateObject();
    int total = cJSON_GetArraySize(tasks);
    int i = 0;
    int completed = 0;
    int waiting = 0;
    int failed = 0;

    {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "name", "模型包更新");
        cJSON_AddStringToObject(item, "key", "remote-upgrade");
        cJSON_AddStringToObject(item, "type", "network");
        cJSON_AddStringToObject(item, "entry", "scripts/remote_upgrade.sh");
        cJSON_AddStringToObject(item, "status", file_exists("scripts/remote_upgrade.sh") ? "ready" : "missing");
        cJSON_AddStringToObject(item, "description", "模拟生成模型更新任务并记录版本回执。");
        cJSON_AddItemToArray(channels, item);
    }
    {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "name", "接口检测");
        cJSON_AddStringToObject(item, "key", "serial-upgrade");
        cJSON_AddStringToObject(item, "type", "serial");
        cJSON_AddStringToObject(item, "entry", "scripts/local_serial_upgrade.sh");
        cJSON_AddStringToObject(item, "status", serial_port_available() ? "ready" : "waiting");
        cJSON_AddStringToObject(item, "description", "检测本地接口端口并输出分割服务维护回执。");
        cJSON_AddItemToArray(channels, item);
    }
    {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "name", "归档处理日志");
        cJSON_AddStringToObject(item, "key", "collect-logs");
        cJSON_AddStringToObject(item, "type", "ops");
        cJSON_AddStringToObject(item, "entry", "scripts/collect_logs.sh");
        cJSON_AddStringToObject(item, "status", file_exists("scripts/collect_logs.sh") ? "ready" : "missing");
        cJSON_AddStringToObject(item, "description", "汇总处理链路日志并生成可回传 bundle。");
        cJSON_AddItemToArray(channels, item);
    }
    {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "name", "重启分割服务");
        cJSON_AddStringToObject(item, "key", "restart-service");
        cJSON_AddStringToObject(item, "type", "ops");
        cJSON_AddStringToObject(item, "entry", "scripts/restart_service.sh");
        cJSON_AddStringToObject(item, "status", file_exists("scripts/restart_service.sh") ? "ready" : "missing");
        cJSON_AddStringToObject(item, "description", "模拟重启分割服务，并将结果写入追溯。");
        cJSON_AddItemToArray(channels, item);
    }

    for (i = 0; i < total; ++i) {
        cJSON *task = cJSON_GetArrayItem(tasks, i);
        const char *status = get_json_string(task, "status", "waiting");
        if (strcmp(status, "completed") == 0) {
            completed++;
        } else if (strcmp(status, "failed") == 0) {
            failed++;
        } else {
            waiting++;
        }
    }

    cJSON_AddNumberToObject(summary, "totalCount", total);
    cJSON_AddNumberToObject(summary, "completedCount", completed);
    cJSON_AddNumberToObject(summary, "waitingCount", waiting);
    cJSON_AddNumberToObject(summary, "failedCount", failed);
    cJSON_AddStringToObject(summary, "health", failed > 0 ? "warning" : "healthy");

    cJSON_AddItemToObject(datas, "summary", summary);
    cJSON_AddItemToObject(datas, "channels", channels);
    cJSON_AddItemToObject(datas, "tasks", tasks);
    return datas;
}

void maintenance_prepare_environment(void)
{
    cJSON *profile = NULL;
    cJSON *case_store = NULL;
    cJSON *infer_tasks = NULL;
    cJSON *review_records = NULL;
    cJSON *runtime_config = NULL;

    ensure_dir("data");
    ensure_dir("scripts");
    ensure_dir("web");
    ensure_dir(LOCAL_LOG_DIR);
    ensure_dir("logs/bundles");
    ensure_dir(CASE_ROOT_DIR);

    if (!file_exists(TRACE_RECORD_FILE)) {
        cJSON *records = cJSON_CreateArray();
        save_json_file(TRACE_RECORD_FILE, records);
        cJSON_Delete(records);
        append_trace_record("部署记录", "初始化 edge_maintain_prj 维护工程底座。", "完成");
    }

    if (!file_exists(NODE_STATE_FILE)) {
        cJSON *state = load_or_create_node_state(0);
        cJSON_Delete(state);
    }
    if (!file_exists(UPGRADE_TASK_FILE)) {
        cJSON *tasks = cJSON_CreateArray();
        save_json_file(UPGRADE_TASK_FILE, tasks);
        cJSON_Delete(tasks);
    }
    case_store = load_or_create_case_store();
    cJSON_Delete(case_store);
    infer_tasks = load_or_create_inference_tasks();
    cJSON_Delete(infer_tasks);
    review_records = load_or_create_review_records();
    cJSON_Delete(review_records);
    runtime_config = load_or_create_runtime_config();
    cJSON_Delete(runtime_config);
    profile = load_or_create_lung_app_profile();
    if (profile_uses_default_lung_config(profile)) {
        cJSON *detection = auto_detect_lung_app_profile(profile);
        cJSON_Delete(detection);
    }
    cJSON_Delete(profile);

    ensure_file_with_seed(
        EDGE_RUNTIME_LOG_FILE,
        "2026-04-04 13:00:12 [INFO] edge-maintain-goahead started on local node\n"
        "2026-04-04 13:06:21 [WARN] dashboard heartbeat scheduler is waiting for remote target\n");
    ensure_file_with_seed(
        EDGE_AGENT_LOG_FILE,
        "2026-04-04 13:01:44 [INFO] edge-log-agent initialized with local cache mode\n"
        "2026-04-04 13:09:30 [ERROR] edge-sync-agent failed to resolve uplink endpoint\n");
    ensure_file_with_seed(
        EDGE_UPGRADE_LOG_FILE,
        "2026-04-04 13:03:18 [INFO] upgrade task queue created\n"
        "2026-04-04 13:11:07 [WARN] serial upgrade channel is waiting for tty device\n");
    ensure_file_with_seed(
        LUNG_APP_RUNTIME_LOG_FILE,
        "2026-04-04 13:15:12 [INFO] lung function service bootstrap finished\n"
        "2026-04-04 13:18:36 [WARN] spirometer device is waiting for calibration command\n");
}

void maintenance_summary_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *datas = cJSON_CreateObject();
    cJSON *modules = cJSON_CreateArray();
    cJSON *node = load_or_create_node_state(0);

    cJSON_AddItemToObject(datas, "node", node);

    {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "key", "node");
        cJSON_AddStringToObject(item, "title", "影像接入与预处理");
        cJSON_AddStringToObject(item, "status", "ready");
        cJSON_AddStringToObject(item, "summary", "已补齐推理节点静态信息、实时资源、网络接口和服务状态展示，可直接支撑影像接入与预处理环境检查。");
        cJSON_AddStringToObject(item, "nextStep", "继续接入多格式影像导入、预处理链路状态和节点同步能力。");
        cJSON_AddItemToArray(modules, item);
    }
    {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "key", "log");
        cJSON_AddStringToObject(item, "title", "过程质控与可视化准备");
        cJSON_AddStringToObject(item, "status", "ready");
        cJSON_AddStringToObject(item, "summary", "已接入系统日志与本地处理日志快照，并支持等级统计、异常摘要和日志源状态展示，可作为可视化前的过程质控面板。");
        cJSON_AddStringToObject(item, "nextStep", "继续补齐预处理、推理和可视化链路的错误归因与批量补传规则。");
        cJSON_AddItemToArray(modules, item);
    }
    {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "key", "upgrade");
        cJSON_AddStringToObject(item, "title", "自动分割工作台");
        cJSON_AddStringToObject(item, "status", "ready");
        cJSON_AddStringToObject(item, "summary", "已补齐模型更新、服务重启、日志打包和验证动作的任务回执链路，并能将执行结果写入任务记录。");
        cJSON_AddStringToObject(item, "nextStep", "继续接入真实模型包校验、版本切换和回滚机制。");
        cJSON_AddItemToArray(modules, item);
    }
    {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "key", "trace");
        cJSON_AddStringToObject(item, "title", "量化分析与报告追踪");
        cJSON_AddStringToObject(item, "status", "ready");
        cJSON_AddStringToObject(item, "summary", "已补齐量化结果追溯摘要、分类统计、里程碑检查点与人工验证/基线/巡检留痕，开始形成分析闭环。");
        cJSON_AddStringToObject(item, "nextStep", "继续接入数据审计、配置比对和自动告警规则。");
        cJSON_AddItemToArray(modules, item);
    }

    cJSON_AddItemToObject(datas, "modules", modules);
    add_common_response(response, datas);
    write_json_response(wp, response);
}

void node_snapshot_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *state = load_or_create_node_state(0);
    cJSON *datas = build_node_snapshot(state);

    cJSON_Delete(state);
    add_common_response(response, datas);
    write_json_response(wp, response);
}

void node_heartbeat_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *state = load_or_create_node_state(1);
    cJSON *datas = build_node_snapshot(state);
    cJSON *node = cJSON_GetObjectItemCaseSensitive(datas, "node");
    char summary[160] = {0};
    int heartbeatCount = get_json_int(node, "heartbeatCount", 0);

    snprintf(summary, sizeof(summary), "节点心跳已更新，第 %d 次状态上报完成。", heartbeatCount);
    cJSON_AddStringToObject(datas, "summary", summary);
    cJSON_Delete(state);
    add_common_response(response, datas);
    write_json_response(wp, response);
}

void log_snapshot_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *datas = build_log_snapshot();

    add_common_response(response, datas);
    write_json_response(wp, response);
}

void node_services_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *datas = cJSON_CreateObject();
    cJSON *services = cJSON_CreateArray();
    char state_buffer[64] = {0};

    add_service_entry(
        services,
        "edge-maintain-goahead",
        "本地 Web 服务",
        process_status("edge-maintain-goahead|goahead", state_buffer, sizeof(state_buffer)),
        "process",
        "维护前端与本地接口的统一入口。",
        process_count_for_pattern("edge-maintain-goahead|goahead"));

    add_service_entry(
        services,
        "edge-log-agent",
        "日志采集代理",
        process_status("edge-log-agent", state_buffer, sizeof(state_buffer)),
        "process",
        "预留给业务日志监听、缓存和批量上传。",
        process_count_for_pattern("edge-log-agent"));

    add_service_entry(
        services,
        "edge-sync-agent",
        "边云同步代理",
        process_status("edge-sync-agent", state_buffer, sizeof(state_buffer)),
        "process",
        "用于后续对接节点注册、自动心跳和命令队列。",
        process_count_for_pattern("edge-sync-agent"));

    add_service_entry(
        services,
        "serial-upgrade",
        "接口检测助手",
        serial_port_available() ? "ready" : "waiting",
        "device",
        serial_port_available() ? "检测到本地接口设备，可继续接入分割服务维护链路。" : "当前未检测到接口设备。",
        serial_port_available() ? 1 : 0);

    add_service_entry(
        services,
        "trace-store",
        "追溯记录存储",
        file_exists(TRACE_RECORD_FILE) ? "ready" : "missing",
        "filesystem",
        "记录节点注册、心跳和后续维护动作。",
        file_exists(TRACE_RECORD_FILE) ? 1 : 0);

    cJSON_AddItemToObject(datas, "services", services);
    cJSON_AddNumberToObject(datas, "totalSize", cJSON_GetArraySize(services));
    add_common_response(response, datas);
    write_json_response(wp, response);
}

void lung_app_snapshot_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *datas = build_lung_app_snapshot();

    add_common_response(response, datas);
    write_json_response(wp, response);
}

void lung_app_profile_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *datas = NULL;
    cJSON *profile = load_or_create_lung_app_profile();
    char *appName = websGetVar(wp, "appName", "");
    char *processPattern = websGetVar(wp, "processPattern", "");
    char *versionFile = websGetVar(wp, "versionFile", "");
    char *startupCommand = websGetVar(wp, "startupCommand", "");
    char *notes = websGetVar(wp, "notes", "");
    char *logPaths = websGetVar(wp, "logPaths", "");

    if (appName && *appName) {
        set_profile_string(profile, "appName", appName);
        set_profile_string(profile, "processPattern", processPattern);
        set_profile_string(profile, "versionFile", versionFile);
        set_profile_string(profile, "startupCommand", startupCommand);
        set_profile_string(profile, "notes", notes);
        replace_profile_log_paths(profile, logPaths);
        save_json_file(LUNG_APP_PROFILE_FILE, profile);
    }

    datas = build_lung_app_snapshot();
    cJSON_AddStringToObject(datas, "summary", appName && *appName ? "分割服务配置已保存。" : "已读取当前分割服务配置。");
    cJSON_Delete(profile);
    add_common_response(response, datas);
    write_json_response(wp, response);
}

void lung_app_auto_detect_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *profile = load_or_create_lung_app_profile();
    cJSON *detection = auto_detect_lung_app_profile(profile);
    cJSON *datas = build_lung_app_snapshot();

    cJSON_AddItemToObject(datas, "detection", detection);
    cJSON_AddStringToObject(datas, "summary", get_json_string(detection, "summary", "自动识别已完成。"));
    cJSON_Delete(profile);
    add_common_response(response, datas);
    write_json_response(wp, response);
}

void upgrade_snapshot_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *datas = build_upgrade_snapshot();

    add_common_response(response, datas);
    write_json_response(wp, response);
}

void maintenance_action_fun(Webs *wp)
{
    char *action = websGetVar(wp, "action", "");
    char *target = websGetVar(wp, "target", "");
    char *version = websGetVar(wp, "version", "0.1.1");
    char *service = websGetVar(wp, "service", "edge-log-agent");
    char command[512] = {0};
    char output[8192] = {0};
    char summary[256] = {0};
    char now_text[64] = {0};
    char version_text[64] = {0};
    const char *task_target = "-";
    const char *channel = "ops";
    const char *trace_category = "维护动作";
    const char *status = "waiting";
    int should_create_task = 0;
    int inline_action = 0;
    int exit_code = 0;
    cJSON *response = cJSON_CreateObject();
    cJSON *datas = cJSON_CreateObject();
    cJSON *task = NULL;

    if (strcmp(action, "remote-upgrade") == 0) {
        snprintf(command, sizeof(command), "sh scripts/remote_upgrade.sh '%s'", version);
        snprintf(summary, sizeof(summary), "已创建模型更新任务，目标版本 %s。", version);
        channel = "remote";
        task_target = version;
        trace_category = "版本升级";
        should_create_task = 1;
    } else if (strcmp(action, "serial-upgrade") == 0) {
        snprintf(command, sizeof(command), "sh scripts/local_serial_upgrade.sh '%s'", target && *target ? target : "/dev/ttyUSB0");
        snprintf(summary, sizeof(summary), "已执行接口检测，目标端口 %s。", target && *target ? target : "/dev/ttyUSB0");
        channel = "serial";
        task_target = target && *target ? target : "/dev/ttyUSB0";
        trace_category = "接口升级";
        should_create_task = 1;
    } else if (strcmp(action, "collect-logs") == 0) {
        snprintf(command, sizeof(command), "sh scripts/collect_logs.sh");
        snprintf(summary, sizeof(summary), "已执行处理日志归档动作。");
        channel = "ops";
        task_target = "logs/bundles";
        trace_category = "日志归档";
        should_create_task = 1;
    } else if (strcmp(action, "restart-service") == 0) {
        snprintf(command, sizeof(command), "sh scripts/restart_service.sh '%s'", service);
        snprintf(summary, sizeof(summary), "已执行分割服务重启动作，目标服务 %s。", service);
        channel = "ops";
        task_target = service;
        trace_category = "维护动作";
        should_create_task = 1;
    } else if (strcmp(action, "record-validation") == 0) {
        snprintf(summary, sizeof(summary), "已记录一次分割结果验证。");
        trace_category = "验证记录";
        inline_action = 1;
    } else if (strcmp(action, "record-baseline") == 0) {
        snprintf(summary, sizeof(summary), "已记录当前模型版本基线。");
        trace_category = "模型基线";
        inline_action = 1;
    } else if (strcmp(action, "record-patrol") == 0) {
        snprintf(summary, sizeof(summary), "已写入一次处理链路巡检留痕。");
        trace_category = "巡检记录";
        inline_action = 1;
    } else if (strcmp(action, "clear-cases") == 0) {
        snprintf(summary, sizeof(summary), "已清空全部病例数据。");
        trace_category = "病例清理";
        inline_action = 1;
    } else {
        websSetStatus(wp, 400);
        cJSON_AddNumberToObject(response, "resp_code", -1);
        cJSON_AddStringToObject(response, "resp_msg", "unknown action");
        cJSON_AddStringToObject(response, "resp_target", "null");
        cJSON_AddItemToObject(response, "datas", datas);
        write_json_response(wp, response);
        return;
    }

    if (inline_action) {
        get_iso_time(now_text, sizeof(now_text));
        if (strcmp(action, "record-validation") == 0) {
            update_node_state_checkpoint("lastValidationAt", now_text, "validationStatus", "completed", NULL, NULL);
            snprintf(output, sizeof(output), "validation checkpoint recorded at %s", now_text);
        } else if (strcmp(action, "record-baseline") == 0) {
            cJSON *node = load_or_create_node_state(0);
            strncpy(version_text, get_json_string(node, "softwareVersion", DEFAULT_SOFTWARE_VERSION), sizeof(version_text) - 1);
            cJSON_Delete(node);
            update_node_state_checkpoint("configBaselineAt", now_text, NULL, NULL, "configBaselineVersion", version_text);
            snprintf(output, sizeof(output), "baseline snapshot recorded at %s for version=%s", now_text, version_text);
        } else if (strcmp(action, "record-patrol") == 0) {
        } else if (strcmp(action, "clear-cases") == 0) {
            cJSON *store = load_or_create_case_store();
            delete_path_recursive(CASE_ROOT_DIR);
            ensure_dir_recursive(CASE_ROOT_DIR);
            cJSON_DeleteItemFromObjectCaseSensitive(store, "cases");
            cJSON_AddItemToObject(store, "cases", cJSON_CreateArray());
            set_string_field(store, "currentCaseId", "");
            save_json_file(CASE_STORE_FILE, store);
            cJSON_Delete(store);
            reset_json_array_file(INFERENCE_TASK_FILE);
            reset_json_array_file(REVIEW_RECORD_FILE);
            snprintf(output, sizeof(output), "all case data cleared at %s", now_text);
            update_node_state_checkpoint("lastPatrolAt", now_text, "patrolStatus", "completed", NULL, NULL);
            snprintf(output, sizeof(output), "patrol record saved at %s", now_text);
        }
        status = "completed";
        exit_code = 0;
    } else {
        run_command_with_status(command, output, sizeof(output), &exit_code);
        if (exit_code == 0) {
            status = "completed";
        } else if (strcmp(action, "serial-upgrade") == 0) {
            status = "waiting";
        } else {
            status = "failed";
        }

        if (strcmp(action, "remote-upgrade") == 0 && strcmp(status, "completed") == 0) {
            get_iso_time(now_text, sizeof(now_text));
            update_node_state_checkpoint("updatedAt", now_text, NULL, NULL, "softwareVersion", version);
        }
    }

    if (should_create_task) {
        task = append_upgrade_task_record(channel, action, task_target, status, summary, output);
    }
    append_trace_record(trace_category, summary,
        strcmp(status, "completed") == 0 ? "完成" :
        strcmp(status, "failed") == 0 ? "失败" : "待处理");

    cJSON_AddStringToObject(datas, "action", action);
    cJSON_AddStringToObject(datas, "status", status);
    cJSON_AddStringToObject(datas, "summary", summary);
    cJSON_AddStringToObject(datas, "output", output[0] ? output : "no output");
    cJSON_AddNumberToObject(datas, "exitCode", exit_code);
    cJSON_AddItemToObject(datas, "task", task ? task : cJSON_CreateNull());
    add_common_response(response, datas);
    write_json_response(wp, response);
}

void upgrade_channels_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *snapshot = build_upgrade_snapshot();
    cJSON *datas = cJSON_CreateObject();
    cJSON *channels = cJSON_DetachItemFromObject(snapshot, "channels");
    cJSON_AddItemToObject(datas, "channels", channels);
    cJSON_Delete(snapshot);
    add_common_response(response, datas);
    write_json_response(wp, response);
}

void trace_records_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *datas = cJSON_CreateObject();
    cJSON *records = load_or_create_trace_records();

    cJSON_AddItemToObject(datas, "records", records);
    cJSON_AddNumberToObject(datas, "totalSize", cJSON_GetArraySize(records));
    add_common_response(response, datas);
    write_json_response(wp, response);
}

void trace_snapshot_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *datas = build_trace_snapshot();

    add_common_response(response, datas);
    write_json_response(wp, response);
}

void case_summary_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *datas = build_case_summary_payload(websGetVar(wp, "caseId", ""));
    add_common_response(response, datas);
    write_json_response(wp, response);
}

void runtime_config_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *config = load_or_create_runtime_config();
    cJSON *datas = cJSON_CreateObject();
    char *inferenceCommand = websGetVar(wp, "inferenceCommand", "");
    char *processorScript = websGetVar(wp, "processorScript", "");
    char *imageModelDir = websGetVar(wp, "imageModelDir", "");
    char *selectedImageModel = websGetVar(wp, "selectedImageModel", "");
    char *workDir = websGetVar(wp, "workDir", "");
    char *outputRoot = websGetVar(wp, "outputRoot", "");
    char *timeoutSec = websGetVar(wp, "timeoutSec", "");

    if ((inferenceCommand && *inferenceCommand) || (processorScript && *processorScript) ||
        (imageModelDir && *imageModelDir) || (selectedImageModel && *selectedImageModel) ||
        (workDir && *workDir) || (outputRoot && *outputRoot) || (timeoutSec && *timeoutSec)) {
        if (inferenceCommand && *inferenceCommand) set_string_field(config, "inferenceCommand", inferenceCommand);
        if (processorScript && *processorScript) set_string_field(config, "processorScript", processorScript);
        if (imageModelDir && *imageModelDir) set_string_field(config, "imageModelDir", imageModelDir);
        if (selectedImageModel && *selectedImageModel) set_string_field(config, "selectedImageModel", selectedImageModel);
        if (workDir && *workDir) set_string_field(config, "workDir", workDir);
        if (outputRoot && *outputRoot) set_string_field(config, "outputRoot", outputRoot);
        if (timeoutSec && *timeoutSec) {
            cJSON_DeleteItemFromObjectCaseSensitive(config, "timeoutSec");
            cJSON_AddNumberToObject(config, "timeoutSec", atoi(timeoutSec) > 0 ? atoi(timeoutSec) : 60);
        }
    }

    image_processor_ensure_runtime_config(config);
    image_processor_append_runtime_datas(config, datas);
    cJSON_AddItemToObject(datas, "config", cJSON_Duplicate(config, 1));
    save_json_file(RUNTIME_CONFIG_FILE, config);
    cJSON_AddStringToObject(datas, "summary",
        ((inferenceCommand && *inferenceCommand) || (processorScript && *processorScript) ||
         (imageModelDir && *imageModelDir) || (selectedImageModel && *selectedImageModel) ||
         (workDir && *workDir) || (outputRoot && *outputRoot) || (timeoutSec && *timeoutSec))
            ? "推理配置已保存。"
            : "已读取当前推理配置。");
    cJSON_Delete(config);
    add_common_response(response, datas);
    write_json_response(wp, response);
}

void case_asset_fun(Webs *wp)
{
    char *caseId = websGetVar(wp, "caseId", "");
    char *scope = websGetVar(wp, "scope", "output");
    char *file = websGetVar(wp, "file", "");
    char path[MAX_PATH_TEXT];
    char case_dir[MAX_PATH_TEXT];
    char input_dir[MAX_PATH_TEXT];
    char output_dir[MAX_PATH_TEXT];
    FILE *fp = NULL;
    struct stat st;
    char buffer[8192];
    size_t bytes;

    if (!caseId || !*caseId || !file || !*file || strstr(file, "..") || strchr(file, '/')) {
        websError(wp, 400, "invalid case asset request");
        return;
    }

    get_case_paths(caseId, case_dir, sizeof(case_dir), input_dir, sizeof(input_dir), output_dir, sizeof(output_dir));
    if (strcmp(scope, "input") == 0) {
        join_path2(path, sizeof(path), input_dir, file);
    } else {
        join_path2(path, sizeof(path), output_dir, file);
    }
    if (stat(path, &st) != 0) {
        websError(wp, 404, "asset not found");
        return;
    }
    fp = fopen(path, "rb");
    if (!fp) {
        websError(wp, 500, "cannot open asset");
        return;
    }
    websSetStatus(wp, 200);
    websWriteHeaders(wp, st.st_size, 0);
    websWriteHeader(wp, "Content-Type", guess_content_type(path));
    websWriteEndHeaders(wp);
    while ((bytes = fread(buffer, 1, sizeof(buffer), fp)) > 0) {
        websWriteBlock(wp, buffer, bytes);
    }
    fclose(fp);
    websDone(wp);
}

void case_upload_fun(Webs *wp)
{
    const char *modality_names[] = { "T1", "T1C", "T2", "FLAIR" };
    cJSON *response = cJSON_CreateObject();
    cJSON *datas = cJSON_CreateObject();
    cJSON *store = NULL;
    cJSON *meta = NULL;
    cJSON *modalities = NULL;
    cJSON *case_item = NULL;
    cJSON *existing_case = NULL;
    char *caseName = websGetVar(wp, "caseName", "");
    char *patientId = websGetVar(wp, "patientId", "");
    char *caseIdParam = websGetVar(wp, "caseId", "");
    char *modalityParam = websGetVar(wp, "modality", "");
    char case_id[64];
    char created_at[64];
    char case_dir[MAX_PATH_TEXT];
    char input_dir[MAX_PATH_TEXT];
    char output_dir[MAX_PATH_TEXT];
    int ready_count = 0;
    int processed_uploads = 0;
    int i;
    WebsKey *upload_key = NULL;

    if (!scaselessmatch(wp->method, "POST")) {
        websError(wp, 405, "only POST is supported");
        return;
    }

    store = load_or_create_case_store();
    if (caseIdParam && *caseIdParam) {
        strncpy(case_id, caseIdParam, sizeof(case_id) - 1);
        case_id[sizeof(case_id) - 1] = '\0';
        meta = load_case_meta(case_id);
    } else {
        existing_case = find_case_by_identity(get_case_array(store), caseName, patientId);
        if (existing_case) {
            strncpy(case_id, get_json_string(existing_case, "caseId", ""), sizeof(case_id) - 1);
            case_id[sizeof(case_id) - 1] = '\0';
            meta = load_case_meta(case_id);
        } else {
            create_case_id(case_id, sizeof(case_id));
            meta = NULL;
        }
    }
    if (!meta) {
        meta = cJSON_CreateObject();
        get_iso_time(created_at, sizeof(created_at));
        cJSON_AddStringToObject(meta, "caseId", case_id);
        cJSON_AddStringToObject(meta, "caseName", safe_case_name(caseName, case_id));
        cJSON_AddStringToObject(meta, "patientId", patientId ? patientId : "");
        cJSON_AddStringToObject(meta, "createdAt", created_at);
        modalities = cJSON_CreateObject();
        cJSON_AddItemToObject(meta, "modalities", modalities);
        for (i = 0; i < 4; ++i) {
          cJSON *item = cJSON_CreateObject();
          cJSON_AddStringToObject(item, "fileName", "");
          cJSON_AddStringToObject(item, "status", "missing");
          cJSON_AddItemToObject(modalities, modality_names[i], item);
        }
    } else {
        modalities = cJSON_GetObjectItemCaseSensitive(meta, "modalities");
    }
    get_case_paths(case_id, case_dir, sizeof(case_dir), input_dir, sizeof(input_dir), output_dir, sizeof(output_dir));
    ensure_dir_recursive(case_dir);
    ensure_dir_recursive(input_dir);
    ensure_dir_recursive(output_dir);
    set_string_field(meta, "inputDir", input_dir);
    set_string_field(meta, "outputDir", output_dir);
    if (caseName && *caseName) set_string_field(meta, "caseName", caseName);
    if (patientId && *patientId) set_string_field(meta, "patientId", patientId);

    upload_key = wp->files ? hashFirst(wp->files) : NULL;
    while (upload_key) {
        WebsUpload *up = upload_key->content.value.symbol;
        const char *field_name = upload_key->name.valid ? upload_key->name.value.string : "";
        int target_index = -1;

        if (up && up->filename && up->clientFilename && is_supported_image_file(up->clientFilename)) {
            target_index = modality_index_from_name(field_name, up->clientFilename);
            if (target_index < 0 && modalityParam && *modalityParam) {
                target_index = modality_index_from_name(modalityParam, up->clientFilename);
            }
            if (target_index < 0) {
                target_index = modality_index_from_name(NULL, up->clientFilename);
            }
            if (target_index >= 0 && target_index < 4) {
                if (save_case_modality_upload(modalities, input_dir, modality_names[target_index], up) == 0) {
                    processed_uploads++;
                }
            }
        }
        upload_key = hashNext(wp->files, upload_key);
    }

    for (i = 0; i < 4; ++i) {
        cJSON *item = cJSON_GetObjectItemCaseSensitive(modalities, modality_names[i]);
        if (item && strcmp(get_json_string(item, "status", ""), "ready") == 0) {
            ready_count++;
        }
    }

    set_string_field(meta, "preprocessStatus", ready_count == 4 ? "ready" : "waiting");
    ensure_profile_string(meta, "inferenceStatus", "waiting", NULL);
    ensure_profile_string(meta, "resultStatus", "waiting", NULL);
    ensure_profile_string(meta, "reviewStatus", "pending", NULL);
    save_case_meta(case_id, meta);

    case_item = find_case_by_id(get_case_array(store), case_id);
    if (!case_item) {
        case_item = cJSON_CreateObject();
        add_case_index_item(store, case_item);
    }
    set_string_field(case_item, "caseId", case_id);
    set_string_field(case_item, "caseName", get_json_string(meta, "caseName", case_id));
    set_string_field(case_item, "patientId", get_json_string(meta, "patientId", ""));
    set_string_field(case_item, "createdAt", get_json_string(meta, "createdAt", created_at));
    set_string_field(case_item, "uploadStatus", ready_count == 4 ? "completed" : "partial");
    set_string_field(case_item, "preprocessStatus", ready_count == 4 ? "ready" : "waiting");
    set_string_field(case_item, "inferenceStatus", get_json_string(meta, "inferenceStatus", "waiting"));
    set_string_field(case_item, "resultStatus", get_json_string(meta, "resultStatus", "waiting"));
    set_string_field(case_item, "reviewStatus", get_json_string(meta, "reviewStatus", "pending"));
    cJSON_DeleteItemFromObjectCaseSensitive(case_item, "modalitiesReady");
    cJSON_AddNumberToObject(case_item, "modalitiesReady", ready_count);
    set_string_field(case_item, "caseDir", case_dir);
    set_string_field(store, "currentCaseId", case_id);
    cJSON_AddItemToObject(datas, "case", cJSON_Duplicate(case_item, 1));
    save_json_file(CASE_STORE_FILE, store);
    cJSON_Delete(store);
    append_trace_record("病例导入", "已创建新的影像病例并完成基础预处理检查。", ready_count == 4 ? "完成" : "待处理");

    cJSON_AddItemToObject(datas, "meta", cJSON_Duplicate(meta, 1));
    cJSON_AddStringToObject(datas, "summary", ready_count == 4 ? "病例已上传，4 个模态均已就绪。" : (processed_uploads > 0 ? "病例已创建，但仍有模态缺失或文件校验失败。" : "未收到有效的病例图片，请重新选择 4 个模态文件。"));
    cJSON_Delete(meta);
    cJSON_AddStringToObject(datas, "caseId", case_id);
    add_common_response(response, datas);
    write_json_response(wp, response);
}

void case_clear_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *datas = cJSON_CreateObject();
    cJSON *store = load_or_create_case_store();
    char *scope = websGetVar(wp, "scope", "all");
    char *caseId = websGetVar(wp, "caseId", "");

    if (!scaselessmatch(wp->method, "POST")) {
        cJSON_Delete(store);
        websError(wp, 405, "only POST is supported");
        return;
    }

    if (scope && strcmp(scope, "all") == 0) {
        delete_path_recursive(CASE_ROOT_DIR);
        ensure_dir_recursive(CASE_ROOT_DIR);
        cJSON_DeleteItemFromObjectCaseSensitive(store, "cases");
        cJSON_AddItemToObject(store, "cases", cJSON_CreateArray());
        set_string_field(store, "currentCaseId", "");
        save_json_file(CASE_STORE_FILE, store);
        reset_json_array_file(INFERENCE_TASK_FILE);
        reset_json_array_file(REVIEW_RECORD_FILE);
        cJSON_AddStringToObject(datas, "summary", "已清空全部病例数据。");
        cJSON_AddStringToObject(datas, "currentCaseId", "");
        cJSON_AddNumberToObject(datas, "remainingCases", 0);
        append_trace_record("病例清理", "已清空全部病例数据和处理结果。", "完成");
    } else if (scope && strcmp(scope, "current") == 0) {
        cJSON *current = find_current_case(store, caseId);
        cJSON *inference_tasks = NULL;
        cJSON *review_records = NULL;
        cJSON *cases = get_case_array(store);
        char case_id[128] = {0};
        char case_dir[MAX_PATH_TEXT];
        char input_dir[MAX_PATH_TEXT];
        char output_dir[MAX_PATH_TEXT];
        int remaining_cases = 0;
        int removed_inference_tasks = 0;
        int removed_review_records = 0;

        if (!current) {
            cJSON_AddStringToObject(datas, "summary", "当前没有可清除的病例。");
            cJSON_AddStringToObject(datas, "currentCaseId", get_json_string(store, "currentCaseId", ""));
            cJSON_AddNumberToObject(datas, "remainingCases", cases ? cJSON_GetArraySize(cases) : 0);
            cJSON_Delete(store);
            add_common_response(response, datas);
            write_json_response(wp, response);
            return;
        }

        strncpy(case_id, get_json_string(current, "caseId", ""), sizeof(case_id) - 1);
        case_id[sizeof(case_id) - 1] = '\0';
        get_case_paths(case_id, case_dir, sizeof(case_dir), input_dir, sizeof(input_dir), output_dir, sizeof(output_dir));
        delete_path_recursive(case_dir);

        remove_items_by_case_id(cases, "caseId", case_id);
        set_current_case_to_latest(store);
        save_json_file(CASE_STORE_FILE, store);

        inference_tasks = load_or_create_inference_tasks();
        removed_inference_tasks = remove_items_by_case_id(inference_tasks, "caseId", case_id);
        save_json_file(INFERENCE_TASK_FILE, inference_tasks);
        cJSON_Delete(inference_tasks);

        review_records = load_or_create_review_records();
        removed_review_records = remove_items_by_case_id(review_records, "caseId", case_id);
        save_json_file(REVIEW_RECORD_FILE, review_records);
        cJSON_Delete(review_records);

        remaining_cases = cJSON_GetArraySize(get_case_array(store));
        cJSON_AddStringToObject(
            datas,
            "summary",
            remaining_cases > 0 ? "已清除当前病例，已切换到最新剩余病例。" : "已清除当前病例，当前没有剩余病例。");
        cJSON_AddStringToObject(datas, "removedCaseId", case_id);
        cJSON_AddStringToObject(datas, "currentCaseId", get_json_string(store, "currentCaseId", ""));
        cJSON_AddNumberToObject(datas, "remainingCases", remaining_cases);
        cJSON_AddNumberToObject(datas, "removedInferenceTasks", removed_inference_tasks);
        cJSON_AddNumberToObject(datas, "removedReviewRecords", removed_review_records);
        append_trace_record("病例清理", "已清除当前病例及其处理结果。", "完成");
    } else {
        cJSON_AddStringToObject(datas, "summary", "暂不支持该清理范围。");
        cJSON_AddStringToObject(datas, "currentCaseId", get_json_string(store, "currentCaseId", ""));
        cJSON_AddNumberToObject(datas, "remainingCases", cJSON_GetArraySize(get_case_array(store)));
    }

    cJSON_Delete(store);
    add_common_response(response, datas);
    write_json_response(wp, response);
}

void run_inference_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *datas = cJSON_CreateObject();
    cJSON *store = load_or_create_case_store();
    cJSON *config = load_or_create_runtime_config();
    cJSON *meta = NULL;
    cJSON *task = NULL;
    cJSON *metrics = NULL;
    cJSON *current = find_current_case(store, websGetVar(wp, "caseId", ""));
    char case_id[128];
    char case_dir[MAX_PATH_TEXT];
    char input_dir[MAX_PATH_TEXT];
    char output_dir[MAX_PATH_TEXT];
    char output[MAX_OUTPUT_TEXT];

    output[0] = '\0';
    if (!current) {
        cJSON_Delete(store);
        cJSON_Delete(config);
        websError(wp, 400, "no case available");
        return;
    }

    strncpy(case_id, get_json_string(current, "caseId", ""), sizeof(case_id) - 1);
    case_id[sizeof(case_id) - 1] = '\0';
    meta = load_case_meta(case_id);
    if (!meta) {
        cJSON_Delete(store);
        cJSON_Delete(config);
        websError(wp, 400, "current case metadata is missing");
        return;
    }

    get_case_paths(case_id, case_dir, sizeof(case_dir), input_dir, sizeof(input_dir), output_dir, sizeof(output_dir));
    build_runtime_output_dir(config, case_id, output_dir, sizeof(output_dir));
    ensure_dir_recursive(output_dir);

    if (image_processor_run_case(config, meta, case_id, input_dir, output_dir, output, sizeof(output), &metrics) == 0) {
        update_case_status(case_id, "inferenceStatus", "completed");
        update_case_status(case_id, "resultStatus", "ready");
        task = append_inference_task_record(case_id, "completed", "病例推理已完成，结果目录结构校验通过。", output);
        append_trace_record("病例推理", "病例推理已完成，结果目录结构校验通过。", "完成");
        cJSON_AddItemToObject(datas, "metrics", metrics);
        cJSON_AddItemToObject(datas, "task", task);
        cJSON_AddStringToObject(datas, "caseId", case_id);
        cJSON_AddStringToObject(datas, "outputDir", output_dir);
        cJSON_AddStringToObject(datas, "summary", "病例推理已完成。");
        cJSON_AddStringToObject(datas, "output", output);
        cJSON_Delete(meta);
        cJSON_Delete(store);
        cJSON_Delete(config);
        add_common_response(response, datas);
        write_json_response(wp, response);
        return;
    }

    update_case_status(case_id, "inferenceStatus", "failed");
    update_case_status(case_id, "resultStatus", "waiting");
    task = append_inference_task_record(case_id, "failed", "病例推理失败或输出目录结构不完整。", output);
    append_trace_record("病例推理", "病例推理失败或输出目录结构不完整。", "失败");
    cJSON_AddItemToObject(datas, "task", task);
    cJSON_AddStringToObject(datas, "caseId", case_id);
    cJSON_AddStringToObject(datas, "outputDir", output_dir);
    cJSON_AddStringToObject(datas, "summary", "病例推理失败。");
    cJSON_AddStringToObject(datas, "output", output);
    cJSON_Delete(meta);
    cJSON_Delete(store);
    cJSON_Delete(config);
    add_common_response(response, datas);
    write_json_response(wp, response);
}

void visualization_snapshot_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *datas = cJSON_CreateObject();
    cJSON *store = load_or_create_case_store();
    cJSON *current = find_current_case(store, websGetVar(wp, "caseId", ""));
    cJSON *meta = NULL;
    char case_id[128];
    char case_dir[MAX_PATH_TEXT];
    char input_dir[MAX_PATH_TEXT];
    char output_dir[MAX_PATH_TEXT];
    cJSON *views = cJSON_CreateArray();

    if (!current) {
        cJSON_AddItemToObject(datas, "views", views);
        cJSON_AddStringToObject(datas, "summary", "当前还没有病例。");
        cJSON_Delete(store);
        add_common_response(response, datas);
        write_json_response(wp, response);
        return;
    }

    strncpy(case_id, get_json_string(current, "caseId", ""), sizeof(case_id) - 1);
    case_id[sizeof(case_id) - 1] = '\0';
    get_case_paths(case_id, case_dir, sizeof(case_dir), input_dir, sizeof(input_dir), output_dir, sizeof(output_dir));
    {
        cJSON *config = load_or_create_runtime_config();
        build_runtime_output_dir(config, case_id, output_dir, sizeof(output_dir));
        cJSON_Delete(config);
    }
    meta = load_case_meta(case_id);
    if (meta) {
        image_processor_build_visualization_views(case_id, meta, output_dir, views);
        cJSON_Delete(meta);
    }
    cJSON_AddStringToObject(datas, "caseId", case_id);
    cJSON_AddItemToObject(datas, "views", views);
    cJSON_AddStringToObject(datas, "summary", "已读取三视图结果快照。");
    cJSON_Delete(store);
    add_common_response(response, datas);
    write_json_response(wp, response);
}

void report_snapshot_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *datas = cJSON_CreateObject();
    cJSON *store = load_or_create_case_store();
    cJSON *current = find_current_case(store, websGetVar(wp, "caseId", ""));
    cJSON *reviews = load_or_create_review_records();
    cJSON *payload = NULL;
    char error_text[256] = {0};
    char case_id[128] = {0};

    if (!current) {
        cJSON_AddStringToObject(datas, "summary", "当前还没有病例。");
        cJSON_Delete(store);
        cJSON_Delete(reviews);
        add_common_response(response, datas);
        write_json_response(wp, response);
        return;
    }

    strncpy(case_id, get_json_string(current, "caseId", ""), sizeof(case_id) - 1);
    case_id[sizeof(case_id) - 1] = '\0';
    if (build_report_payload(current, reviews, &payload, error_text, sizeof(error_text)) == 0) {
        cJSON_Delete(datas);
        datas = payload;
    } else {
        cJSON_AddStringToObject(datas, "caseId", case_id);
        cJSON_AddStringToObject(datas, "summary", error_text[0] ? error_text : "当前病例尚未生成有效的 metrics.json。");
    }
    cJSON_Delete(store);
    cJSON_Delete(reviews);
    add_common_response(response, datas);
    write_json_response(wp, response);
}

void report_export_fun(Webs *wp)
{
    cJSON *store = load_or_create_case_store();
    cJSON *current = find_current_case(store, websGetVar(wp, "caseId", ""));
    cJSON *reviews = load_or_create_review_records();
    cJSON *payload = NULL;
    char *format = websGetVar(wp, "format", "");
    char error_text[512] = {0};
    char case_id[128];
    char export_dir[MAX_PATH_TEXT];
    char json_path[MAX_PATH_TEXT];
    char txt_path[MAX_PATH_TEXT];
    char docx_path[MAX_PATH_TEXT];
    char command_output[MAX_OUTPUT_TEXT] = {0};
    char download_name[256];

    if (!scaselessmatch(wp->method, "GET")) {
        cJSON_Delete(store);
        cJSON_Delete(reviews);
        write_text_response(wp, 405, "text/plain; charset=utf-8", "only GET is supported");
        return;
    }
    if (!current) {
        cJSON_Delete(store);
        cJSON_Delete(reviews);
        write_text_response(wp, 400, "text/plain; charset=utf-8", "当前还没有病例。");
        return;
    }
    if (!format || !*format) {
        cJSON_Delete(store);
        cJSON_Delete(reviews);
        write_text_response(wp, 400, "text/plain; charset=utf-8", "缺少导出格式参数 format。");
        return;
    }

    if (build_report_payload(current, reviews, &payload, error_text, sizeof(error_text)) != 0) {
        cJSON_Delete(store);
        cJSON_Delete(reviews);
        write_text_response(wp, 400, "text/plain; charset=utf-8",
            error_text[0] ? error_text : "当前病例尚未生成可导出的诊断结果。");
        return;
    }

    strncpy(case_id, get_json_string(payload, "caseId", ""), sizeof(case_id) - 1);
    case_id[sizeof(case_id) - 1] = '\0';
    get_report_export_paths(case_id, export_dir, sizeof(export_dir),
        json_path, sizeof(json_path), txt_path, sizeof(txt_path), docx_path, sizeof(docx_path));
    ensure_dir_recursive(export_dir);
    if (save_json_file(json_path, payload) != 0) {
        cJSON_Delete(payload);
        cJSON_Delete(store);
        cJSON_Delete(reviews);
        write_text_response(wp, 500, "text/plain; charset=utf-8", "诊断结果 JSON 导出文件生成失败。");
        return;
    }

    if (strcmp(format, "json") == 0) {
        snprintf(download_name, sizeof(download_name), "diagnosis-report_%s.json", case_id);
        if (stream_file_response(wp, json_path, download_name) != 0) {
            write_text_response(wp, 500, "text/plain; charset=utf-8", "诊断结果 JSON 文件下载失败。");
        }
    } else if (strcmp(format, "txt") == 0) {
        snprintf(download_name, sizeof(download_name), "diagnosis-report_%s.txt", case_id);
        if (write_report_text_file(txt_path, payload) != 0) {
            cJSON_Delete(payload);
            cJSON_Delete(store);
            cJSON_Delete(reviews);
            write_text_response(wp, 500, "text/plain; charset=utf-8", "诊断结果 TXT 导出文件生成失败。");
            return;
        }
        if (stream_file_response(wp, txt_path, download_name) != 0) {
            write_text_response(wp, 500, "text/plain; charset=utf-8", "诊断结果 TXT 文件下载失败。");
        }
    } else if (strcmp(format, "docx") == 0) {
        snprintf(download_name, sizeof(download_name), "diagnosis-report_%s.docx", case_id);
        if (run_report_docx_export(json_path, docx_path, command_output, sizeof(command_output)) != 0) {
            cJSON_Delete(payload);
            cJSON_Delete(store);
            cJSON_Delete(reviews);
            write_text_response(wp, 500, "text/plain; charset=utf-8",
                command_output[0] ? command_output : "缺少 python-docx 或文档生成失败。");
            return;
        }
        if (stream_file_response(wp, docx_path, download_name) != 0) {
            write_text_response(wp, 500, "text/plain; charset=utf-8", "诊断结果 Word 文件下载失败。");
        }
    } else {
        write_text_response(wp, 400, "text/plain; charset=utf-8", "仅支持 json、txt、docx 三种导出格式。");
    }

    cJSON_Delete(payload);
    cJSON_Delete(store);
    cJSON_Delete(reviews);
}

void review_action_fun(Webs *wp)
{
    cJSON *response = cJSON_CreateObject();
    cJSON *datas = cJSON_CreateObject();
    char *caseId = websGetVar(wp, "caseId", "");
    char *status = websGetVar(wp, "status", "");
    char *note = websGetVar(wp, "note", "");
    cJSON *record = NULL;
    if (!caseId || !*caseId || !status || !*status) {
        websError(wp, 400, "caseId and status are required");
        return;
    }
    if (strcmp(status, "approved") != 0 && strcmp(status, "needs_revision") != 0 && strcmp(status, "revised") != 0) {
        websError(wp, 400, "invalid review status");
        return;
    }
    record = append_review_record(caseId, status, note);
    update_case_status(caseId, "reviewStatus", status);
    append_trace_record("审核修正", "已记录一次病例审核/修正反馈。", "完成");
    cJSON_AddItemToObject(datas, "record", record);
    cJSON_AddStringToObject(datas, "summary", "审核修正记录已保存。");
    add_common_response(response, datas);
    write_json_response(wp, response);
}
