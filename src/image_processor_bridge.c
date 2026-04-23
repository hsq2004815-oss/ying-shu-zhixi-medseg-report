#include "image_processor_bridge.h"
#include "cJSON.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define BRIDGE_LEGACY_PROCESSOR_SCRIPT "scripts/model_processors/yolov5_test.py"
#define BRIDGE_LEGACY_IMAGE_MODEL_DIR "runtime/models/image"
#define BRIDGE_DEFAULT_PROCESSOR_SCRIPT "scripts/model_processors/pth_brain_tumor_infer.py"
#define BRIDGE_DEFAULT_IMAGE_MODEL_DIR "runtime/pytorch_models"
#define BRIDGE_PROCESSING_MODE "pytorch_pth_brain_tumor"
#define BRIDGE_MODALITY_OUTPUT_DIR "modalities"
#define BRIDGE_PATH_SIZE 1024
#define BRIDGE_OUTPUT_SIZE 16384

static const char *bridge_get_json_string(cJSON *object, const char *key, const char *fallback)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);
    return (item && cJSON_IsString(item) && item->valuestring) ? item->valuestring : fallback;
}

static void bridge_set_string_field(cJSON *object, const char *key, const char *value)
{
    cJSON_DeleteItemFromObjectCaseSensitive(object, key);
    cJSON_AddStringToObject(object, key, value ? value : "");
}

static int bridge_file_exists(const char *path)
{
    return path && access(path, F_OK) == 0;
}

static int bridge_is_pth_file(const char *filename)
{
    const char *ext = strrchr(filename ? filename : "", '.');
    return ext && strcasecmp(ext, ".pth") == 0;
}

static void bridge_shell_quote(const char *src, char *dest, size_t size)
{
    size_t i = 0;
    size_t j = 0;
    if (!size) {
        return;
    }
    dest[j++] = '\'';
    while (src && src[i] && j + 4 < size) {
        if (src[i] == '\'') {
            dest[j++] = '\'';
            dest[j++] = '\\';
            dest[j++] = '\'';
            dest[j++] = '\'';
        } else {
            dest[j++] = src[i];
        }
        i++;
    }
    if (j < size - 1) {
        dest[j++] = '\'';
    }
    dest[j] = '\0';
}

static void bridge_join_path2(char *buffer, size_t size, const char *a, const char *b)
{
    if (!a || !*a) {
        snprintf(buffer, size, "%s", b ? b : "");
        return;
    }
    if (!b || !*b) {
        snprintf(buffer, size, "%s", a);
        return;
    }
    if (a[strlen(a) - 1] == '/') {
        snprintf(buffer, size, "%s%s", a, b);
    } else {
        snprintf(buffer, size, "%s/%s", a, b);
    }
}

static int bridge_path_is_absolute(const char *path)
{
    return path && path[0] == '/';
}

static void bridge_resolve_runtime_path(const char *work_dir, const char *raw_path, char *buffer, size_t size)
{
    const char *base = (work_dir && *work_dir) ? work_dir : ".";
    const char *target = (raw_path && *raw_path) ? raw_path : "";
    if (bridge_path_is_absolute(target) || !*target) {
        snprintf(buffer, size, "%s", target);
    } else {
        bridge_join_path2(buffer, size, base, target);
    }
}

static int bridge_ensure_dir_recursive(const char *path)
{
    char quoted[BRIDGE_PATH_SIZE * 2];
    char command[BRIDGE_PATH_SIZE * 2 + 32];
    bridge_shell_quote(path, quoted, sizeof(quoted));
    snprintf(command, sizeof(command), "mkdir -p %s", quoted);
    return system(command);
}

static int bridge_copy_file(const char *src, const char *dst)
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

static int bridge_save_json_file(const char *path, cJSON *root)
{
    FILE *fp = NULL;
    char *json_string = cJSON_Print(root);
    if (!json_string) {
        return -1;
    }
    fp = fopen(path, "wb");
    if (!fp) {
        free(json_string);
        return -1;
    }
    fwrite(json_string, 1, strlen(json_string), fp);
    fclose(fp);
    free(json_string);
    return 0;
}

static cJSON *bridge_load_json_file(const char *path)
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
    if (size <= 0 || size > 65536) {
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

static int bridge_run_command_with_status(const char *command, char *buffer, size_t buffer_size, int *exit_code)
{
    FILE *fp = NULL;
    size_t total = 0;
    int status = 0;

    if (exit_code) {
        *exit_code = -1;
    }
    if (buffer_size) {
        memset(buffer, 0, buffer_size);
    }

    fp = popen(command, "r");
    if (!fp) {
        return -1;
    }
    while (!feof(fp) && total + 1 < buffer_size) {
        size_t chunk = fread(buffer + total, 1, buffer_size - 1 - total, fp);
        if (chunk == 0) {
            break;
        }
        total += chunk;
    }
    if (buffer_size) {
        buffer[total] = '\0';
    }
    status = pclose(fp);
    if (exit_code) {
        *exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : status;
    }
    return 0;
}

static void bridge_append_output(char *buffer, size_t size, const char *text)
{
    size_t current = strlen(buffer);
    if (current + 2 >= size) {
        return;
    }
    snprintf(buffer + current, size - current, "%s%s", current ? "\n" : "", text ? text : "");
}

static cJSON *bridge_find_modality_item(cJSON *meta, const char *name)
{
    cJSON *modalities = cJSON_GetObjectItemCaseSensitive(meta, "modalities");
    return modalities ? cJSON_GetObjectItemCaseSensitive(modalities, name) : NULL;
}

static const char *bridge_get_modality_filename(cJSON *meta, const char *name)
{
    cJSON *item = bridge_find_modality_item(meta, name);
    return item ? bridge_get_json_string(item, "fileName", "") : "";
}

static void bridge_join_relative_path(char *buffer, size_t size, const char *left, const char *right)
{
    if (!left || !*left) {
        snprintf(buffer, size, "%s", right ? right : "");
    } else if (!right || !*right) {
        snprintf(buffer, size, "%s", left);
    } else {
        snprintf(buffer, size, "%s/%s", left, right);
    }
}

static void bridge_scan_models_recursive(const char *root_dir, const char *relative_dir,
    cJSON *models, char *selected, size_t selected_size, const char *preferred)
{
    char current_dir[BRIDGE_PATH_SIZE];
    DIR *dir = NULL;
    struct dirent *entry;

    bridge_join_relative_path(current_dir, sizeof(current_dir), root_dir, relative_dir);
    dir = opendir(current_dir);
    if (!dir) {
        return;
    }

    while ((entry = readdir(dir)) != NULL) {
        char child_relative[BRIDGE_PATH_SIZE];
        char child_path[BRIDGE_PATH_SIZE];
        struct stat st;

        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 || strcmp(entry->d_name, "__pycache__") == 0) {
            continue;
        }
        bridge_join_relative_path(child_relative, sizeof(child_relative), relative_dir, entry->d_name);
        bridge_join_path2(child_path, sizeof(child_path), root_dir, child_relative);
        if (stat(child_path, &st) != 0) {
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            bridge_scan_models_recursive(root_dir, child_relative, models, selected, selected_size, preferred);
            continue;
        }
        if (!bridge_is_pth_file(entry->d_name)) {
            continue;
        }
        cJSON_AddItemToArray(models, cJSON_CreateString(child_relative));
        if (preferred && *preferred && strcmp(preferred, child_relative) == 0) {
            snprintf(selected, selected_size, "%s", child_relative);
        }
    }
    closedir(dir);
}

static void bridge_scan_models(const char *model_dir, cJSON *models, char *selected, size_t selected_size, const char *preferred)
{
    selected[0] = '\0';
    bridge_scan_models_recursive(model_dir, "", models, selected, selected_size, preferred);
}

static int bridge_selected_model_modality(const char *selected_model, char *modality, size_t size)
{
    char lower[256];
    size_t i;

    if (!selected_model || !*selected_model || !modality || !size) {
        return -1;
    }
    strncpy(lower, selected_model, sizeof(lower) - 1);
    lower[sizeof(lower) - 1] = '\0';
    for (i = 0; i < strlen(lower); ++i) {
        lower[i] = (char) tolower(lower[i]);
    }
    if (strstr(lower, "flair")) {
        snprintf(modality, size, "FLAIR");
        return 0;
    }
    if (strstr(lower, "t2")) {
        snprintf(modality, size, "T2");
        return 0;
    }
    if (strstr(lower, "t1")) {
        snprintf(modality, size, "T1");
        return 0;
    }
    return -1;
}

void image_processor_ensure_runtime_config(cJSON *config)
{
    if (!config || !cJSON_IsObject(config)) {
        return;
    }
    if (!cJSON_GetObjectItemCaseSensitive(config, "processorScript")) {
        cJSON_AddStringToObject(config, "processorScript", BRIDGE_DEFAULT_PROCESSOR_SCRIPT);
    } else if (strcmp(bridge_get_json_string(config, "processorScript", ""), BRIDGE_LEGACY_PROCESSOR_SCRIPT) == 0) {
        bridge_set_string_field(config, "processorScript", BRIDGE_DEFAULT_PROCESSOR_SCRIPT);
    }
    if (!cJSON_GetObjectItemCaseSensitive(config, "imageModelDir")) {
        cJSON_AddStringToObject(config, "imageModelDir", BRIDGE_DEFAULT_IMAGE_MODEL_DIR);
    } else if (strcmp(bridge_get_json_string(config, "imageModelDir", ""), BRIDGE_LEGACY_IMAGE_MODEL_DIR) == 0) {
        bridge_set_string_field(config, "imageModelDir", BRIDGE_DEFAULT_IMAGE_MODEL_DIR);
    }
    if (!cJSON_GetObjectItemCaseSensitive(config, "selectedImageModel")) {
        cJSON_AddStringToObject(config, "selectedImageModel", "");
    } else if (!bridge_is_pth_file(bridge_get_json_string(config, "selectedImageModel", ""))) {
        bridge_set_string_field(config, "selectedImageModel", "");
    }
}

void image_processor_append_runtime_datas(cJSON *config, cJSON *datas)
{
    char work_dir[BRIDGE_PATH_SIZE];
    char model_dir[BRIDGE_PATH_SIZE];
    char selected[256] = {0};
    cJSON *models = cJSON_CreateArray();

    image_processor_ensure_runtime_config(config);
    snprintf(work_dir, sizeof(work_dir), "%s", bridge_get_json_string(config, "workDir", "."));
    if (!work_dir[0]) {
        snprintf(work_dir, sizeof(work_dir), ".");
    }
    bridge_resolve_runtime_path(work_dir, bridge_get_json_string(config, "imageModelDir", BRIDGE_DEFAULT_IMAGE_MODEL_DIR), model_dir, sizeof(model_dir));
    bridge_ensure_dir_recursive(model_dir);
    bridge_scan_models(model_dir, models, selected, sizeof(selected), bridge_get_json_string(config, "selectedImageModel", ""));
    bridge_set_string_field(config, "selectedImageModel", selected);
    cJSON_DeleteItemFromObjectCaseSensitive(config, "availableImageModels");
    cJSON_AddItemToObject(config, "availableImageModels", cJSON_Duplicate(models, 1));
    cJSON_AddItemToObject(datas, "availableImageModels", models);
}

static int bridge_write_metrics(const char *output_dir, cJSON *config, const char **processed_names, int processed_count, cJSON **metrics_out)
{
    char metrics_path[BRIDGE_PATH_SIZE];
    cJSON *metrics = cJSON_CreateObject();
    cJSON *processed = cJSON_CreateArray();
    int i;

    cJSON_AddNumberToObject(metrics, "enhancing_tumor_volume", 0);
    cJSON_AddNumberToObject(metrics, "edema_volume", 0);
    cJSON_AddNumberToObject(metrics, "necrotic_core_volume", 0);
    cJSON_AddNumberToObject(metrics, "total_tumor_volume", 0);
    cJSON_AddNumberToObject(metrics, "max_diameter", 0);
    cJSON_AddNumberToObject(metrics, "boundary_irregularity", 0);
    cJSON_AddStringToObject(metrics, "selected_model", bridge_get_json_string(config, "selectedImageModel", ""));
    cJSON_AddStringToObject(metrics, "processor_script", bridge_get_json_string(config, "processorScript", BRIDGE_DEFAULT_PROCESSOR_SCRIPT));
    cJSON_AddStringToObject(metrics, "processing_mode", BRIDGE_PROCESSING_MODE);
    for (i = 0; i < processed_count; ++i) {
        cJSON_AddItemToArray(processed, cJSON_CreateString(processed_names[i]));
    }
    cJSON_AddItemToObject(metrics, "processed_modalities", processed);

    bridge_join_path2(metrics_path, sizeof(metrics_path), output_dir, "metrics.json");
    if (bridge_save_json_file(metrics_path, metrics) != 0) {
        cJSON_Delete(metrics);
        return -1;
    }
    *metrics_out = metrics;
    return 0;
}

static int bridge_prepare_contract_outputs(cJSON *meta, const char *input_dir, const char *output_dir,
    char processed_paths[4][BRIDGE_PATH_SIZE], char *output, size_t output_size, cJSON *config, cJSON **metrics_out)
{
    const char *origin_modalities[] = {"T1", "T1C", "T2"};
    const char *origin_targets[] = {"axial.png", "coronal.png", "sagittal.png"};
    const char *mask_targets[] = {"axial_mask.png", "coronal_mask.png", "sagittal_mask.png"};
    char src[BRIDGE_PATH_SIZE];
    char dst[BRIDGE_PATH_SIZE];
    const char *processed_names[4] = {"T1", "T1C", "T2", "FLAIR"};
    const char *metrics_names[4];
    int processed_count = 0;
    int i;

    for (i = 0; i < 3; ++i) {
        const char *file_name = bridge_get_modality_filename(meta, origin_modalities[i]);
        if (!file_name || !*file_name) {
            snprintf(output, output_size, "模态 %s 缺少输入文件。", origin_modalities[i]);
            return -1;
        }
        bridge_join_path2(src, sizeof(src), input_dir, file_name);
        bridge_join_path2(dst, sizeof(dst), output_dir, origin_targets[i]);
        if (bridge_copy_file(src, dst) != 0) {
            snprintf(output, output_size, "无法生成视图文件 %s。", origin_targets[i]);
            return -1;
        }
    }

    for (i = 0; i < 2; ++i) {
        bridge_join_path2(dst, sizeof(dst), output_dir, mask_targets[i]);
        if (bridge_copy_file(processed_paths[i], dst) != 0) {
            snprintf(output, output_size, "无法生成处理结果文件 %s。", mask_targets[i]);
            return -1;
        }
    }

    bridge_join_path2(dst, sizeof(dst), output_dir, mask_targets[2]);
    if (processed_paths[3][0]) {
        if (bridge_copy_file(processed_paths[3], dst) != 0) {
            snprintf(output, output_size, "无法生成 FLAIR 处理结果文件。");
            return -1;
        }
    } else if (bridge_copy_file(processed_paths[2], dst) != 0) {
        snprintf(output, output_size, "无法使用 T2 处理结果回退生成 %s。", mask_targets[2]);
        return -1;
    }

    for (i = 0; i < 4; ++i) {
        if (processed_paths[i][0]) {
            metrics_names[processed_count++] = processed_names[i];
        }
    }
    if (bridge_write_metrics(output_dir, config, metrics_names, processed_count, metrics_out) != 0) {
        snprintf(output, output_size, "无法写入 metrics.json。");
        return -1;
    }
    return 0;
}

static int bridge_run_processor_for_modality(cJSON *config, const char *work_dir, const char *processor_script,
    const char *model_path, const char *input_path, const char *output_path, const char *output_dir,
    const char *case_id, const char *modality, char *command_output, size_t command_output_size, int *exit_code)
{
    char work_q[BRIDGE_PATH_SIZE * 2];
    char script_q[BRIDGE_PATH_SIZE * 2];
    char model_q[BRIDGE_PATH_SIZE * 2];
    char input_q[BRIDGE_PATH_SIZE * 2];
    char output_q[BRIDGE_PATH_SIZE * 2];
    char output_dir_q[BRIDGE_PATH_SIZE * 2];
    char case_id_q[BRIDGE_PATH_SIZE * 2];
    char modality_q[BRIDGE_PATH_SIZE * 2];
    char command[BRIDGE_OUTPUT_SIZE];
    int timeout_sec = 60;
    cJSON *timeout_obj = cJSON_GetObjectItemCaseSensitive(config, "timeoutSec");

    if (timeout_obj && cJSON_IsNumber(timeout_obj) && timeout_obj->valueint > 0) {
        timeout_sec = timeout_obj->valueint;
    }
    bridge_shell_quote(work_dir, work_q, sizeof(work_q));
    bridge_shell_quote(processor_script, script_q, sizeof(script_q));
    bridge_shell_quote(model_path, model_q, sizeof(model_q));
    bridge_shell_quote(input_path, input_q, sizeof(input_q));
    bridge_shell_quote(output_path, output_q, sizeof(output_q));
    bridge_shell_quote(output_dir, output_dir_q, sizeof(output_dir_q));
    bridge_shell_quote(case_id, case_id_q, sizeof(case_id_q));
    bridge_shell_quote(modality, modality_q, sizeof(modality_q));
    snprintf(command, sizeof(command),
        "cd %s && timeout %ds python3 %s %s %s %s %s %s %s 2>&1",
        work_q, timeout_sec, script_q, input_q, output_q, model_q, output_dir_q, case_id_q, modality_q);
    return bridge_run_command_with_status(command, command_output, command_output_size, exit_code);
}

static void bridge_build_result_file(char *buffer, size_t size, const char *output_dir, const char *modality)
{
    time_t now = time(NULL);
    struct tm tm_value;
    char stamp[32];

    localtime_r(&now, &tm_value);
    strftime(stamp, sizeof(stamp), "%Y%m%d%H%M%S", &tm_value);
    snprintf(buffer, size, "%s/%s_%s_%d_mask.png", output_dir, modality ? modality : "result", stamp, getpid());
}

int image_processor_run_case(cJSON *config, cJSON *meta, const char *case_id, const char *input_dir,
    const char *output_dir, char *output, size_t output_size, cJSON **metrics_out)
{
    char work_dir[BRIDGE_PATH_SIZE];
    char processor_script[BRIDGE_PATH_SIZE];
    char processor_script_full[BRIDGE_PATH_SIZE];
    char model_dir[BRIDGE_PATH_SIZE];
    char selected_model[256] = {0};
    char model_path[BRIDGE_PATH_SIZE];
    char input_path[BRIDGE_PATH_SIZE];
    char processed_path[BRIDGE_PATH_SIZE];
    char step_output[BRIDGE_OUTPUT_SIZE];
    char modality[32] = {0};
    cJSON *metrics = NULL;
    int exit_code = -1;

    if (!output_size) {
        return -1;
    }
    output[0] = '\0';
    *metrics_out = NULL;
    image_processor_ensure_runtime_config(config);

    snprintf(work_dir, sizeof(work_dir), "%s", bridge_get_json_string(config, "workDir", "."));
    if (!work_dir[0]) {
        snprintf(work_dir, sizeof(work_dir), ".");
    }
    snprintf(processor_script, sizeof(processor_script), "%s", bridge_get_json_string(config, "processorScript", BRIDGE_DEFAULT_PROCESSOR_SCRIPT));
    if (!processor_script[0]) {
        snprintf(output, output_size, "未配置处理脚本。");
        return -1;
    }

    bridge_resolve_runtime_path(work_dir, processor_script, processor_script_full, sizeof(processor_script_full));
    if (!bridge_file_exists(processor_script_full)) {
        snprintf(output, output_size, "处理脚本不存在: %s", processor_script_full);
        return -1;
    }

    bridge_resolve_runtime_path(work_dir, bridge_get_json_string(config, "imageModelDir", BRIDGE_DEFAULT_IMAGE_MODEL_DIR), model_dir, sizeof(model_dir));
    bridge_ensure_dir_recursive(model_dir);
    {
        cJSON *models = cJSON_CreateArray();
        bridge_scan_models(model_dir, models, selected_model, sizeof(selected_model), bridge_get_json_string(config, "selectedImageModel", ""));
        cJSON_Delete(models);
    }
    if (!selected_model[0]) {
        snprintf(output, output_size, "未配置可用 PTH 模型，请先在自动分割页选择本地 .pth 模型。");
        return -1;
    }
    if (bridge_selected_model_modality(selected_model, modality, sizeof(modality)) != 0) {
        snprintf(output, output_size, "无法从所选模型识别处理模态: %s", selected_model);
        return -1;
    }
    bridge_set_string_field(config, "selectedImageModel", selected_model);
    bridge_join_path2(model_path, sizeof(model_path), model_dir, selected_model);
    if (!bridge_file_exists(model_path)) {
        snprintf(output, output_size, "所选模型不存在: %s", model_path);
        return -1;
    }

    bridge_ensure_dir_recursive(output_dir);
    {
        const char *file_name = bridge_get_modality_filename(meta, modality);
        step_output[0] = '\0';
        if (!file_name || !*file_name) {
            snprintf(output, output_size, "当前病例缺少所选模型对应模态 %s 的输入文件。", modality);
            return -1;
        }
        bridge_join_path2(input_path, sizeof(input_path), input_dir, file_name);
        if (!bridge_file_exists(input_path)) {
            snprintf(output, output_size, "模态 %s 输入文件不存在: %s", modality, input_path);
            return -1;
        }
        bridge_build_result_file(processed_path, sizeof(processed_path), output_dir, modality);
        bridge_run_processor_for_modality(config, work_dir, processor_script, model_path, input_path,
            processed_path, output_dir, case_id, modality, step_output, sizeof(step_output), &exit_code);
        snprintf(output, output_size, "%s: %s", modality, step_output[0] ? step_output : "(no output)");
        if (exit_code != 0 || !bridge_file_exists(processed_path)) {
            snprintf(output, output_size, "模态 %s 处理失败。%s", modality, step_output[0] ? step_output : "");
            return -1;
        }
    }

    {
        char metrics_path[BRIDGE_PATH_SIZE];
        bridge_join_path2(metrics_path, sizeof(metrics_path), output_dir, "metrics.json");
        metrics = bridge_load_json_file(metrics_path);
        if (!metrics || !cJSON_IsObject(metrics)) {
            if (metrics) {
                cJSON_Delete(metrics);
            }
            snprintf(output, output_size, "PTH 推理完成，但未生成有效 metrics.json。");
            return -1;
        }
        *metrics_out = metrics;
    }
    return 0;
}

void image_processor_build_visualization_views(const char *case_id, cJSON *meta, const char *output_dir, cJSON *views)
{
    const char *view_names[] = {"axial", "coronal", "sagittal"};
    const char *origin_modalities[] = {"T1", "T1C", "T2"};
    char views_path[BRIDGE_PATH_SIZE];
    int i;

    bridge_join_path2(views_path, sizeof(views_path), output_dir, "views.json");
    if (bridge_file_exists(views_path)) {
        cJSON *saved_views = bridge_load_json_file(views_path);
        if (saved_views && cJSON_IsArray(saved_views)) {
            for (i = 0; i < cJSON_GetArraySize(saved_views); ++i) {
                cJSON *item = cJSON_GetArrayItem(saved_views, i);
                if (item) {
                    cJSON_AddItemToArray(views, cJSON_Duplicate(item, 1));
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
        cJSON *item = cJSON_CreateObject();
        const char *origin_file = bridge_get_modality_filename(meta, origin_modalities[i]);
        char mask_file[64];
        char mask_path[BRIDGE_PATH_SIZE];
        char origin_url[BRIDGE_PATH_SIZE];
        char mask_url[BRIDGE_PATH_SIZE];
        snprintf(mask_file, sizeof(mask_file), "%s_mask.png", view_names[i]);
        bridge_join_path2(mask_path, sizeof(mask_path), output_dir, mask_file);
        if (origin_file && *origin_file) {
            snprintf(origin_url, sizeof(origin_url), "/action/caseAsset?caseId=%s&scope=input&file=%s", case_id, origin_file);
        } else {
            origin_url[0] = '\0';
        }
        snprintf(mask_url, sizeof(mask_url), "/action/caseAsset?caseId=%s&scope=output&file=%s", case_id, mask_file);
        cJSON_AddStringToObject(item, "name", view_names[i]);
        cJSON_AddStringToObject(item, "status", (origin_file && *origin_file && bridge_file_exists(mask_path)) ? "ready" : "waiting");
        cJSON_AddStringToObject(item, "originUrl", origin_url);
        cJSON_AddStringToObject(item, "maskUrl", bridge_file_exists(mask_path) ? mask_url : "");
        cJSON_AddItemToArray(views, item);
    }
}

void image_processor_append_report_metadata(cJSON *metrics, char *text, size_t size)
{
    const char *selected_model;
    const char *processor_script;
    const char *processing_mode;
    cJSON *processed_modalities;
    size_t current;

    if (!metrics || !text || !size) {
        return;
    }
    selected_model = bridge_get_json_string(metrics, "selected_model", "");
    processor_script = bridge_get_json_string(metrics, "processor_script", "");
    processing_mode = bridge_get_json_string(metrics, "processing_mode", "");
    processed_modalities = cJSON_GetObjectItemCaseSensitive(metrics, "processed_modalities");
    current = strlen(text);
    if (selected_model[0] && current + 64 < size) {
        current += snprintf(text + current, size - current, "\n当前模型: %s", selected_model);
    }
    if (processor_script[0] && current + 96 < size) {
        current += snprintf(text + current, size - current, "\n处理脚本: %s", processor_script);
    }
    if (processing_mode[0] && current + 64 < size) {
        current += snprintf(text + current, size - current, "\n处理方式: %s", processing_mode);
    }
    if (processed_modalities && cJSON_IsArray(processed_modalities) && current + 64 < size) {
        snprintf(text + current, size - current, "\n处理模态数: %d", cJSON_GetArraySize(processed_modalities));
    }
}
