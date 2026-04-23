#include "goahead.h"
#include "cJSON.h"
#include "loginmanage.h"
#include "devicestatus.h"
#include "maintenance_api.h"

static int finished = 0;

static void logHeader(void)
{
    char home[ME_GOAHEAD_LIMIT_STRING];

    getcwd(home, sizeof(home));
    logmsg(2, "Configuration for %s", ME_TITLE);
    logmsg(2, "---------------------------------------------");
    logmsg(2, "Version:            %s", ME_VERSION);
    logmsg(2, "BuildType:          %s", ME_DEBUG ? "Debug" : "Release");
    logmsg(2, "CPU:                %s", ME_CPU);
    logmsg(2, "OS:                 %s", ME_OS);
    logmsg(2, "Host:               %s", home);
    logmsg(2, "Project:            edge_maintain_prj");
}

MAIN(goahead, int argc, char **argv, char **envp)
{
    char *documents, *endpoints, *endpoint, *route, *auth, *tok;

    route = "web_cfg/route.txt";
    auth = "web_cfg/auth.txt";

    logSetPath("stdout:2");
    documents = ME_GOAHEAD_DOCUMENTS;

    if (websOpen(documents, route) < 0) {
        error("Cannot initialize server. Exiting.");
        return -1;
    }
#if ME_GOAHEAD_AUTH
    if (auth && websLoad(auth) < 0) {
        error("Cannot load %s", auth);
        return -1;
    }
#endif

    logHeader();
    maintenance_prepare_environment();

    endpoints = sclone(ME_GOAHEAD_LISTEN);
    for (endpoint = stok(endpoints, ", \t", &tok); endpoint; endpoint = stok(NULL, ", \t,", &tok)) {
        if (websListen(endpoint) < 0) {
            wfree(endpoints);
            return -1;
        }
    }
    wfree(endpoints);

    websDefineAction("mylogin", func_action_mylogin);
    websDefineAction("overview", overview_fun);
    websDefineAction("syslog", syslog_fun);
    websDefineAction("lastlog", lastlog_fun);
    websDefineAction("maintenanceSummary", maintenance_summary_fun);
    websDefineAction("nodeSnapshot", node_snapshot_fun);
    websDefineAction("nodeHeartbeat", node_heartbeat_fun);
    websDefineAction("logSnapshot", log_snapshot_fun);
    websDefineAction("nodeServices", node_services_fun);
    websDefineAction("lungAppSnapshot", lung_app_snapshot_fun);
    websDefineAction("lungAppProfile", lung_app_profile_fun);
    websDefineAction("lungAppAutoDetect", lung_app_auto_detect_fun);
    websDefineAction("upgradeSnapshot", upgrade_snapshot_fun);
    websDefineAction("maintenanceAction", maintenance_action_fun);
    websDefineAction("upgradeChannels", upgrade_channels_fun);
    websDefineAction("traceRecords", trace_records_fun);
    websDefineAction("traceSnapshot", trace_snapshot_fun);
    websDefineAction("caseSummary", case_summary_fun);
    websDefineAction("caseUpload", case_upload_fun);
    websDefineAction("caseClear", case_clear_fun);
    websDefineAction("runtimeConfig", runtime_config_fun);
    websDefineAction("runInference", run_inference_fun);
    websDefineAction("visualizationSnapshot", visualization_snapshot_fun);
    websDefineAction("reportSnapshot", report_snapshot_fun);
    websDefineAction("reportExport", report_export_fun);
    websDefineAction("reviewAction", review_action_fun);
    websDefineAction("caseAsset", case_asset_fun);

    logmsg(2, "edge maintain actions registered");
    websServiceEvents(&finished);
    logmsg(1, "Instructed to exit");
    websClose();

    return 0;
}
