#ifndef MAINTENANCE_API_H_
#define MAINTENANCE_API_H_

#include "goahead.h"

void maintenance_prepare_environment(void);
void maintenance_summary_fun(Webs *wp);
void node_snapshot_fun(Webs *wp);
void node_heartbeat_fun(Webs *wp);
void log_snapshot_fun(Webs *wp);
void node_services_fun(Webs *wp);
void lung_app_snapshot_fun(Webs *wp);
void lung_app_profile_fun(Webs *wp);
void lung_app_auto_detect_fun(Webs *wp);
void upgrade_snapshot_fun(Webs *wp);
void maintenance_action_fun(Webs *wp);
void upgrade_channels_fun(Webs *wp);
void trace_records_fun(Webs *wp);
void trace_snapshot_fun(Webs *wp);
void case_summary_fun(Webs *wp);
void case_upload_fun(Webs *wp);
void case_clear_fun(Webs *wp);
void runtime_config_fun(Webs *wp);
void run_inference_fun(Webs *wp);
void visualization_snapshot_fun(Webs *wp);
void report_snapshot_fun(Webs *wp);
void report_export_fun(Webs *wp);
void review_action_fun(Webs *wp);
void case_asset_fun(Webs *wp);

#endif
