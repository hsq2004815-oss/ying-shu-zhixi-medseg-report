#ifndef IMAGE_PROCESSOR_BRIDGE_H_
#define IMAGE_PROCESSOR_BRIDGE_H_

#include "goahead.h"
#include "cJSON.h"

void image_processor_ensure_runtime_config(cJSON *config);
void image_processor_append_runtime_datas(cJSON *config, cJSON *datas);
int image_processor_run_case(cJSON *config, cJSON *meta, const char *case_id, const char *input_dir,
    const char *output_dir, char *output, size_t output_size, cJSON **metrics_out);
void image_processor_build_visualization_views(const char *case_id, cJSON *meta, const char *output_dir, cJSON *views);
void image_processor_append_report_metadata(cJSON *metrics, char *text, size_t size);

#endif
