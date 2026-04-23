(function () {
  const config = window.EDGE_MAINTAIN_CONFIG || {};
  const app = document.getElementById("app");
  const views = ["overview", "node", "logs", "upgrade", "trace", "accounts", "ai"];
  const CASE_MODALITY_SPECS = [
    { key: "t1", name: "T1", detail: "解剖结构基准，用于观察肿瘤与邻近脑组织的空间关系。" },
    { key: "t1c", name: "T1C", detail: "增强模态，重点标记血脑屏障破坏后的活性肿瘤核心区域。" },
    { key: "t2", name: "T2", detail: "突出显示水肿范围，帮助判断肿瘤对周围组织的压迫程度。" },
    { key: "flair", name: "FLAIR", detail: "精细勾勒浸润边界，尤其适合观察脑室旁和皮层病灶。" }
  ];

  function createEmptyCaseUploadSlot() {
    return {
      file: null,
      previewUrl: "",
      fileName: "",
      fileSize: 0,
      mimeType: ""
    };
  }

  function createCaseUploadDraft() {
    return {
      caseName: "",
      patientId: "",
      modalities: CASE_MODALITY_SPECS.reduce((acc, item) => {
        acc[item.key] = createEmptyCaseUploadSlot();
        return acc;
      }, {})
    };
  }

  const state = {
    activeView: getViewFromHash(),
    summary: null,
    snapshot: null,
    caseSummary: null,
    runtimeConfig: null,
    services: null,
    lungApp: null,
    logs: null,
    upgrade: null,
    trace: null,
    visualization: null,
    report: null,
    actionMessage: "",
    lungProfileMessage: "",
    caseMessage: "",
    runtimeMessage: "",
    reviewMessage: "",
    reportExportMessage: "",
    aiAnalysisMessage: "",
    aiConfigMessage: "",
    lungDetection: null,
    lastActionOutput: "",
    showRecentLogs: false,
    showTraceTimeline: false,
    pollTimer: null,
    caseUploadDraft: createCaseUploadDraft(),
    caseUploadSubmitting: false,
    recon3D: {
      rotateX: -18,
      rotateY: 32,
      scale: 1
    },
    aiAnalysisResult: null,
    aiAnalysisLoading: false,
    qwenConfig: null
  };

  function getViewFromHash() {
    const hash = window.location.hash.replace(/^#\/?/, "").split("?")[0];
    return views.includes(hash) ? hash : "overview";
  }

  function escapeHtml(value) {
    return String(value ?? "")
      .replace(/&/g, "&amp;")
      .replace(/</g, "&lt;")
      .replace(/>/g, "&gt;")
      .replace(/"/g, "&quot;")
      .replace(/'/g, "&#39;");
  }

  async function fetchJson(path) {
    let response;
    try {
      response = await fetch(`${config.apiBase}${path}`, { cache: "no-store" });
    } catch (error) {
      throw new Error(explainFetchFailure(error));
    }
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    return response.json();
  }

  async function postForm(path, fields) {
    const body = new URLSearchParams(fields);
    let response;
    try {
      response = await fetch(`${config.apiBase}${path}`, {
        method: "POST",
        headers: { "Content-Type": "application/x-www-form-urlencoded;charset=UTF-8" },
        body
      });
    } catch (error) {
      throw new Error(explainFetchFailure(error));
    }
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    return response.json();
  }

  async function postMultipart(path, formData) {
    let response;
    try {
      response = await fetch(`${config.apiBase}${path}`, {
        method: "POST",
        body: formData
      });
    } catch (error) {
      throw new Error(explainFetchFailure(error));
    }
    if (!response.ok) {
      let errorMessage = `HTTP ${response.status}`;
      try {
        const errorData = await response.json();
        errorMessage = errorData?.datas?.summary || errorData?.message || errorMessage;
      } catch (error) {
        errorMessage = response.statusText || errorMessage;
      }
      throw new Error(errorMessage);
    }
    return response.json();
  }

  function parseDownloadName(disposition, fallbackName) {
    const match = /filename="([^"]+)"/i.exec(disposition || "");
    return match?.[1] || fallbackName;
  }

  async function downloadFile(path, fallbackName) {
    let response;
    try {
      response = await fetch(`${config.apiBase}${path}`, { cache: "no-store" });
    } catch (error) {
      throw new Error(explainFetchFailure(error));
    }
    if (!response.ok) {
      const message = (await response.text()).trim();
      throw new Error(message || `HTTP ${response.status}`);
    }

    const blob = await response.blob();
    const fileName = parseDownloadName(response.headers.get("Content-Disposition"), fallbackName);
    const url = window.URL.createObjectURL(blob);
    const link = document.createElement("a");
    link.href = url;
    link.download = fileName;
    document.body.appendChild(link);
    link.click();
    link.remove();
    window.setTimeout(() => window.URL.revokeObjectURL(url), 1000);
    return fileName;
  }

  function hasExportableReport(report = state.report?.datas || {}) {
    return Boolean(report.exportText && report.metrics && Object.keys(report.metrics).length);
  }

  function explainFetchFailure(error) {
    const message = String(error?.message || error || "请求失败");
    if (/Failed to fetch|NetworkError|Load failed/i.test(message)) {
      return "无法连接到本地服务，请重新运行 start-edge-maintain.cmd 后刷新页面重试。";
    }
    return message;
  }

  async function loadQwenConfig() {
    try {
      const savedKey = localStorage.getItem("qwen_api_key") || "";
      state.qwenConfig = {
        api_key: savedKey,
        last_updated: localStorage.getItem("qwen_last_updated") || "从未保存"
      };
    } catch (error) {
      state.qwenConfig = { api_key: "", last_updated: "从未保存" };
    }
  }

  async function saveQwenConfig() {
    const apiKey = app.querySelector("#qwen-api-key")?.value?.trim() || "";

    try {
      localStorage.setItem("qwen_api_key", apiKey);
      localStorage.setItem("qwen_last_updated", new Date().toLocaleString());

      state.qwenConfig = {
        api_key: apiKey,
        last_updated: "刚刚保存"
      };
      state.aiConfigMessage = "千问 API Key 已保存到浏览器本地存储";
      render();
    } catch (error) {
      state.aiConfigMessage = `保存失败: ${error.message}`;
      render();
    }
  }

  async function analyzeImageWithQwen(imageFile, prompt) {
    const apiKey = state.qwenConfig?.api_key || "";

    if (!apiKey) {
      state.aiAnalysisMessage = "请先配置千问 API Key";
      state.aiAnalysisLoading = false;
      render();
      return;
    }
    
    state.aiAnalysisLoading = true;
    state.aiAnalysisResult = null;
    state.aiAnalysisMessage = "正在调用千问接口分析图片...";
    render();

    try {
      const base64Image = await fileToBase64(imageFile);

      const response = await fetch(config.qwenApiUrl, {
        method: "POST",
        headers: {
          "Authorization": `Bearer ${apiKey}`,
          "Content-Type": "application/json"
        },
        body: JSON.stringify({
          model: "qwen-vl-plus-latest",
          messages: [
            {
              role: "user",
              content: [
                {
                  type: "text",
                  text: prompt || "请详细分析这张图片的内容，包括场景、对象、颜色、构图等元素。如果是医疗影像，请提供专业的医学分析。"
                },
                {
                  type: "image_url",
                  image_url: {
                    url: base64Image
                  }
                }
              ]
            }
          ],
          max_tokens: 2000
        })
      });

      if (!response.ok) {
        let errorMessage = response.statusText;
        try {
          const errorData = await response.json();
          errorMessage = errorData.error?.message || errorData.message || errorMessage;
        } catch (parseError) {
          errorMessage = response.statusText || "千问接口错误";
        }
        throw new Error(`千问接口错误: ${errorMessage}`);
      }

      const data = await response.json();
      const analysis = data.choices?.[0]?.message?.content || "未收到分析结果";

      state.aiAnalysisResult = analysis;
      state.aiAnalysisMessage = "千问图片分析完成";
      state.aiAnalysisLoading = false;
      render();
    } catch (error) {
      state.aiAnalysisMessage = `图片分析失败: ${error.message}`;
      state.aiAnalysisLoading = false;
      render();
    }
  }

  function fileToBase64(file) {
    return new Promise((resolve, reject) => {
      const reader = new FileReader();
      reader.onload = () => resolve(reader.result);
      reader.onerror = reject;
      reader.readAsDataURL(file);
    });
  }

  function formatBytes(value) {
    const bytes = Number(value || 0);
    if (!bytes) return "0 B";
    if (bytes < 1024) return `${bytes} B`;
    if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KB`;
    return `${(bytes / (1024 * 1024)).toFixed(1)} MB`;
  }

  function revokeCaseUploadPreview(slot) {
    if (slot?.previewUrl && slot.previewUrl.startsWith("blob:")) {
      URL.revokeObjectURL(slot.previewUrl);
    }
  }

  function updateCaseUploadField(field, value) {
    state.caseUploadDraft[field] = value;
  }

  function setCaseUploadFile(key, file) {
    const slot = state.caseUploadDraft.modalities[key];
    if (!slot) return;
    revokeCaseUploadPreview(slot);
    if (!file) {
      state.caseUploadDraft.modalities[key] = createEmptyCaseUploadSlot();
      return;
    }
    state.caseUploadDraft.modalities[key] = {
      file,
      previewUrl: file.type.startsWith("image/") ? URL.createObjectURL(file) : "",
      fileName: file.name,
      fileSize: file.size,
      mimeType: file.type || ""
    };
  }

  function clearCaseUploadDraft() {
    Object.values(state.caseUploadDraft.modalities || {}).forEach(revokeCaseUploadPreview);
    state.caseUploadDraft = createCaseUploadDraft();
  }

  function countSelectedModalities(draft = state.caseUploadDraft) {
    return CASE_MODALITY_SPECS.filter((item) => draft.modalities[item.key]?.file).length;
  }

  function getMissingModalities(draft = state.caseUploadDraft) {
    return CASE_MODALITY_SPECS
      .filter((item) => !draft.modalities[item.key]?.file)
      .map((item) => item.name);
  }

  function statusClass(value) {
    const key = String(value || "").toLowerCase();
    if (["ready", "running", "healthy", "up", "completed"].includes(key)) return "status-ready";
    if (["warning", "waiting", "scaffold"].includes(key)) return "status-warning";
    if (["critical", "error", "failed", "stopped", "missing", "unknown", "down"].includes(key)) return "status-stopped";
    return "status-unknown";
  }

  function formatPercent(value) {
    return `${Number(value || 0).toFixed(1)}%`;
  }

  function clamp(value, min, max) {
    return Math.max(min, Math.min(max, value));
  }

  function modalityLabelFromModel(modelPath) {
    const value = String(modelPath || "").toLowerCase();
    if (value.includes("flair")) return "FLAIR";
    if (value.includes("t2")) return "T2";
    if (value.includes("t1")) return "T1";
    return modelPath || "未选择";
  }

  function runtimeModelOptions(availableModels = []) {
    return (availableModels || []).map((item) => ({
      value: item,
      label: modalityLabelFromModel(item)
    }));
  }

  function viewMeta(view) {
    const meta = {
      overview: ["端边云协同总览", "总览页只展示多模态脑肿瘤量化分析系统的关键状态、主流程和模块进度，不把明细全部铺开。"],
      node: ["影像接入与预处理", "聚焦影像接入、预处理运行环境、推理节点资源和关键服务状态。"],
      logs: ["过程质控与可视化准备", "进入这个模块后才加载预处理、推理与系统日志快照，最近日志默认折叠。"],
      upgrade: ["自动分割工作台", "集中处理模型包更新、分割验证、服务重启和处理日志归档。"],
      trace: ["量化分析、报告与修正追踪", "汇总验证、基线、巡检、报告留痕和人工修正追踪记录。"],
      accounts: ["数据管理与隐私保护", "展示角色权限、数据访问边界、脱敏与审计说明。"],
      ai: ["千问视觉分析", "使用千问视觉模型分析上传的图片，生成详细的分析报告。"]
    };
    return meta[view] || meta.overview;
  }

  async function loadBase(options = {}) {
    const force = Boolean(options.force);
    const touchHeartbeat = Boolean(options.touchHeartbeat);
    if (!force && !touchHeartbeat && state.summary && state.snapshot) return;
    const [summary, snapshot] = await Promise.all([
      fetchJson("/maintenanceSummary"),
      touchHeartbeat ? fetchJson("/nodeHeartbeat") : fetchJson("/nodeSnapshot")
    ]);
    state.summary = summary;
    state.snapshot = snapshot;
    if (!options.keepMessage) {
      state.actionMessage = touchHeartbeat ? snapshot?.datas?.summary || "节点心跳已写入" : "节点状态已刷新";
    }
  }

  async function ensureViewData(view, options = {}) {
    const force = Boolean(options.force);
    await loadBase(options);
    if ((view === "overview" || view === "node" || view === "accounts" || view === "upgrade" || view === "trace") && (force || !state.caseSummary)) {
      state.caseSummary = await fetchJson("/caseSummary");
    }
    if (view === "upgrade" && (force || !state.runtimeConfig)) {
      state.runtimeConfig = await fetchJson("/runtimeConfig");
    }
    if (view === "node" && (force || !state.services || !state.lungApp)) {
      const [services, lungApp] = await Promise.all([
        fetchJson("/nodeServices"),
        fetchJson("/lungAppSnapshot")
      ]);
      state.services = services;
      state.lungApp = lungApp;
    }
    if (view === "logs" && (force || !state.visualization)) {
      state.visualization = await fetchJson("/visualizationSnapshot");
    }
    if (view === "upgrade" && (force || !state.upgrade)) state.upgrade = await fetchJson("/upgradeSnapshot");
    if (view === "trace" && (force || !state.report)) {
      state.report = await fetchJson("/reportSnapshot");
    }
    if (view === "trace" && (force || !state.trace)) state.trace = await fetchJson("/traceSnapshot");
    if (view === "logs" && (force || !state.logs)) state.logs = await fetchJson("/logSnapshot");
    if (view === "ai" && (force || !state.qwenConfig)) {
      await loadQwenConfig();
    }
  }

  async function switchView(view, options = {}) {
    state.activeView = views.includes(view) ? view : "overview";
    await ensureViewData(state.activeView, options);
    render();
  }

  async function refreshCurrent(options = {}) {
    await switchView(state.activeView, { ...options, force: true });
  }

  async function runMaintenanceAction(action) {
    const params = new URLSearchParams({ action });
    const version = state.snapshot?.datas?.node?.softwareVersion || "0.1.0";
    if (action === "remote-upgrade") {
      params.set("version", version === "0.1.0" ? "0.1.1" : version);
      params.set("target", "edge-maintain-package");
    } else if (action === "serial-upgrade") {
      params.set("target", "/dev/ttyUSB0");
    } else if (action === "restart-service") {
      params.set("service", "edge-log-agent");
      params.set("target", "edge-log-agent");
    }
    const result = await fetchJson(`/maintenanceAction?${params.toString()}`);
    state.actionMessage = result?.datas?.summary || "系统维护动作已执行";
    state.lastActionOutput = result?.datas?.output || "";
    state.summary = null;
    state.snapshot = null;
    if (["remote-upgrade", "serial-upgrade", "collect-logs", "restart-service"].includes(action)) state.upgrade = null;
    if (action === "collect-logs") state.logs = null;
    if (["record-validation", "record-baseline", "record-patrol", "remote-upgrade", "serial-upgrade", "collect-logs", "restart-service"].includes(action)) state.trace = null;
    await switchView(state.activeView, { force: true, keepMessage: true });
  }

  function readLungProfileForm() {
    const read = (name) => app.querySelector(`[data-lung-field="${name}"]`)?.value?.trim() || "";
    return {
      appName: read("appName"),
      processPattern: read("processPattern"),
      versionFile: read("versionFile"),
      startupCommand: read("startupCommand"),
      notes: read("notes"),
      logPaths: app.querySelector('[data-lung-field="logPaths"]')?.value || ""
    };
  }

  async function saveLungProfile() {
    const payload = readLungProfileForm();
    const params = new URLSearchParams(payload);
    const result = await fetchJson(`/lungAppProfile?${params.toString()}`);
    state.lungApp = result;
    state.lungDetection = null;
    state.lungProfileMessage = result?.datas?.summary || "分割服务配置已保存";
    render();
  }

  async function autoDetectLungProfile() {
    const result = await fetchJson("/lungAppAutoDetect");
    state.lungApp = result;
    state.lungDetection = result?.datas?.detection || null;
    state.lungProfileMessage = result?.datas?.summary || "已完成自动识别";
    render();
  }

  function readCaseUploadForm() {
    const draft = state.caseUploadDraft || createCaseUploadDraft();
    return {
      caseName: draft.caseName.trim(),
      patientId: draft.patientId.trim(),
      t1: draft.modalities.t1?.file || null,
      t1c: draft.modalities.t1c?.file || null,
      t2: draft.modalities.t2?.file || null,
      flair: draft.modalities.flair?.file || null
    };
  }

  async function uploadCase() {
    if (state.caseUploadSubmitting) return;
    const payload = readCaseUploadForm();
    const missingModalities = getMissingModalities();
    if (!payload.caseName) {
      state.caseMessage = "请先填写病例名称，再上传四模态影像。";
      render();
      return;
    }
    if (missingModalities.length) {
      state.caseMessage = `请补齐 4 个核心模态后再上传，当前缺少：${missingModalities.join("、")}`;
      render();
      return;
    }

    const formData = new FormData();
    state.caseUploadSubmitting = true;
    state.caseMessage = "正在上传四模态病例，请稍候...";
    render();

    try {
      let caseId = "";
      let result = null;
      for (const modality of CASE_MODALITY_SPECS) {
        const singleFormData = new FormData();
        singleFormData.append("caseName", payload.caseName);
        singleFormData.append("patientId", payload.patientId);
        if (caseId) singleFormData.append("caseId", caseId);
        singleFormData.append("modality", modality.name);
        singleFormData.append("image", payload[modality.key]);
        result = await postMultipart("/caseUpload", singleFormData);
        caseId = result?.datas?.caseId || result?.datas?.case?.caseId || caseId;
      }
      state.caseSummary = await fetchJson("/caseSummary");
      state.caseMessage = result?.datas?.summary || "病例已上传";
      state.visualization = null;
      state.report = null;
      state.upgrade = null;
      clearCaseUploadDraft();
      render();
    } catch (error) {
      state.caseMessage = `病例上传失败: ${error.message}`;
      render();
    } finally {
      state.caseUploadSubmitting = false;
      render();
    }
  }

  function readRuntimeConfigForm() {
    const read = (name) => app.querySelector(`[data-runtime-field="${name}"]`)?.value?.trim() || "";
    return {
      processorScript: read("processorScript"),
      imageModelDir: read("imageModelDir"),
      selectedImageModel: read("selectedImageModel"),
      workDir: read("workDir"),
      outputRoot: read("outputRoot"),
      timeoutSec: read("timeoutSec")
    };
  }

  async function saveRuntimeConfig() {
    const payload = readRuntimeConfigForm();
    const result = await fetchJson(`/runtimeConfig?${new URLSearchParams(payload).toString()}`);
    state.runtimeConfig = result;
    state.runtimeMessage = result?.datas?.summary || "推理配置已保存";
    render();
  }

  async function runInference() {
    const payload = readRuntimeConfigForm();
    const runtimeResult = await fetchJson(`/runtimeConfig?${new URLSearchParams(payload).toString()}`);
    const caseId = state.caseSummary?.datas?.currentCaseId || "";
    state.runtimeConfig = runtimeResult;
    state.runtimeMessage = runtimeResult?.datas?.summary || "推理配置已保存";
    const result = await postForm("/runInference", { caseId });
    state.upgrade = result;
    state.caseSummary = await fetchJson("/caseSummary");
    state.visualization = await fetchJson("/visualizationSnapshot");
    state.report = await fetchJson("/reportSnapshot");
    state.trace = await fetchJson("/traceSnapshot");
    state.actionMessage = result?.datas?.summary || "病例推理已执行";
    state.lastActionOutput = result?.datas?.task?.output || result?.datas?.output || "";
    state.reportExportMessage = "";
    render();
  }

  function readReviewForm() {
    return {
      caseId: state.caseSummary?.datas?.currentCaseId || "",
      status: app.querySelector('[data-review-field="status"]')?.value || "",
      note: app.querySelector('[data-review-field="note"]')?.value?.trim() || ""
    };
  }

  async function saveReview() {
    const payload = readReviewForm();
    const result = await postForm("/reviewAction", payload);
    state.report = await fetchJson("/reportSnapshot");
    state.trace = await fetchJson("/traceSnapshot");
    state.caseSummary = await fetchJson("/caseSummary");
    state.reviewMessage = result?.datas?.summary || "审核记录已保存";
    state.reportExportMessage = "";
    render();
  }

  async function clearAllCases() {
    const result = await postForm("/caseClear", { scope: "all" });
    clearCaseUploadDraft();
    state.caseSummary = await fetchJson("/caseSummary");
    state.visualization = await fetchJson("/visualizationSnapshot");
    state.report = await fetchJson("/reportSnapshot");
    state.trace = await fetchJson("/traceSnapshot");
    state.upgrade = await fetchJson("/upgradeSnapshot");
    state.caseMessage = result?.datas?.summary || "已清空全部病例数据";
    state.actionMessage = state.caseMessage;
    state.lastActionOutput = "";
    state.reviewMessage = "";
    state.reportExportMessage = "";
    render();
  }

  async function clearCurrentCase() {
    const currentCaseId = state.caseSummary?.datas?.currentCase?.caseId || "";
    if (!currentCaseId) {
      state.caseMessage = "当前没有可清除的病例";
      render();
      return;
    }
    if (!window.confirm("确认清除当前病例吗？这将删除当前病例的原图、推理结果和审核记录，且无法恢复。")) {
      return;
    }

    const result = await postForm("/caseClear", { scope: "current", caseId: currentCaseId });
    clearCaseUploadDraft();
    state.caseSummary = await fetchJson("/caseSummary");
    state.visualization = await fetchJson("/visualizationSnapshot");
    state.report = await fetchJson("/reportSnapshot");
    state.trace = await fetchJson("/traceSnapshot");
    state.upgrade = await fetchJson("/upgradeSnapshot");
    state.caseMessage = result?.datas?.summary || "已清除当前病例";
    state.actionMessage = state.caseMessage;
    state.lastActionOutput = "";
    state.reviewMessage = "";
    state.reportExportMessage = "";
    render();
  }

  async function downloadReport(format) {
    const currentCaseId = state.caseSummary?.datas?.currentCase?.caseId || "";
    const exportLabels = { docx: "Word", txt: "TXT", json: "JSON" };
    const exportLabel = exportLabels[format] || String(format || "").toUpperCase();

    if (!currentCaseId) {
      state.reportExportMessage = "当前没有可导出的病例";
      render();
      return;
    }

    try {
      const fileName = await downloadFile(
        `/reportExport?${new URLSearchParams({ caseId: currentCaseId, format }).toString()}`,
        `diagnosis-report_${currentCaseId}.${format}`
      );
      state.reportExportMessage = `${exportLabel} 报告已开始下载: ${fileName}`;
    } catch (error) {
      state.reportExportMessage = `导出${exportLabel}失败: ${error.message}`;
    }
    render();
  }

  function getNavItems(modules) {
    const map = Object.fromEntries((modules || []).map((item) => [item.key, item]));
    return [
      { key: "overview", label: "系统总览", hint: "作品概述、核心流程与模块进度", status: "ready" },
      { key: "node", label: "影像接入", hint: "接入配置、预处理环境、节点状态", status: map.node?.status || "unknown" },
      { key: "logs", label: "过程质控", hint: "日志源、异常与处理快照", status: map.log?.status || "unknown" },
      { key: "upgrade", label: "自动分割", hint: "模型更新、验证、服务维护", status: map.upgrade?.status || "unknown" },
      { key: "trace", label: "结果追踪", hint: "量化分析、报告留痕、修正记录", status: map.trace?.status || "unknown" },
      { key: "accounts", label: "数据管理", hint: "角色权限、脱敏与审计说明", status: "ready" },
      { key: "ai", label: "AI分析", hint: "千问图片智能分析", status: "ready" }
    ];
  }

  function renderStatusBadge(value) {
    return `<span class="status ${statusClass(value)}">${escapeHtml(value || "unknown")}</span>`;
  }

  function renderCoreFlowCards() {
    const items = [
      { title: "多格式影像导入与智能解析", detail: "对应病例导入、检查参数解析与空间信息接入。", state: "ready" },
      { title: "标准化影像预处理", detail: "对应推理节点、预处理环境与服务状态检查。", state: "ready" },
      { title: "跨模态肿瘤自动分割", detail: "对应模型工作台、服务维护和分割验证。", state: "ready" },
      { title: "多维结果可视化", detail: "当前以可视化前的过程质控面板承接。", state: "warning" },
      { title: "量化分析与报告生成", detail: "当前以追溯摘要、检查点和报告留痕承接。", state: "ready" },
      { title: "人机协同修正与反馈", detail: "当前以验证、基线、巡检和修正记录映射。", state: "ready" },
      { title: "数据管理与隐私保护", detail: "当前以角色权限、访问边界和审计说明承接。", state: "ready" }
    ];
    return items.map((item) => `
      <article class="module-card module-card-flow">
        <div class="module-meta">
          <h3>${escapeHtml(item.title)}</h3>
          ${renderStatusBadge(item.state)}
        </div>
        <p>${escapeHtml(item.detail)}</p>
      </article>
    `).join("");
  }

  function renderCapabilityCards(modules) {
    return (modules || []).map((item) => `
      <article class="capability-card">
        <div class="module-meta">
          <h3>${escapeHtml(item.title)}</h3>
          ${renderStatusBadge(item.status)}
        </div>
        <p>${escapeHtml(item.summary)}</p>
        <div class="module-foot">
          <span class="module-label">下一步</span>
          <span>${escapeHtml(item.nextStep)}</span>
        </div>
      </article>
    `).join("");
  }

  function miniCards(items) {
    return items.map((item) => `
      <article class="mini-card compact-card metric-card-surface">
        <div class="label">${escapeHtml(item.label)}</div>
        <div class="value ${item.code ? "value-code" : ""}">${escapeHtml(item.value ?? 0)}</div>
        <div class="subtle">${escapeHtml(item.hint || "")}</div>
      </article>
    `).join("");
  }

  function renderModules(modules) {
    return (modules || []).map((item) => `
      <article class="module-card">
        <div class="module-meta">
          <h3>${escapeHtml(item.title)}</h3>
          <span class="status ${statusClass(item.status)}">${escapeHtml(item.status)}</span>
        </div>
        <p>${escapeHtml(item.summary)}</p>
        <div class="module-foot">
          <span class="module-label">下一步</span>
          <span>${escapeHtml(item.nextStep)}</span>
        </div>
      </article>
    `).join("");
  }

  function renderMetrics(metrics) {
    return (metrics || []).map((item) => `
      <article class="metric-card">
        <div class="metric-card-head">
          <strong>${escapeHtml(item.label)}</strong>
          <span>${formatPercent(item.percent)}</span>
        </div>
        <div class="progress"><div class="progress-fill" style="width:${Math.max(4, Math.min(100, Number(item.percent || 0)))}%"></div></div>
        <p>${escapeHtml(item.detail)}</p>
      </article>
    `).join("");
  }

  function renderInterfaces(interfaces) {
    if (!(interfaces || []).length) return `<div class="empty-state">暂无网络接口信息</div>`;
    return `<div class="table-wrap"><table class="data-table"><thead><tr><th>接口名</th><th>IPv4</th><th>MAC</th><th>状态</th></tr></thead><tbody>${interfaces.map((item) => `<tr><td>${escapeHtml(item.name)}</td><td>${escapeHtml(item.ipv4)}</td><td>${escapeHtml(item.mac)}</td><td><span class="status ${statusClass(item.state)}">${escapeHtml(item.state)}</span></td></tr>`).join("")}</tbody></table></div>`;
  }

  function renderServices(services) {
    if (!(services || []).length) return `<div class="empty-state">暂无服务状态</div>`;
    return `<div class="table-wrap"><table class="data-table"><thead><tr><th>服务</th><th>状态</th><th>来源</th><th>实例数</th><th>说明</th></tr></thead><tbody>${services.map((item) => `<tr><td><strong>${escapeHtml(item.label)}</strong><div class="subtle">${escapeHtml(item.name)}</div></td><td><span class="status ${statusClass(item.status)}">${escapeHtml(item.status)}</span></td><td>${escapeHtml(item.source)}</td><td>${escapeHtml(item.count)}</td><td>${escapeHtml(item.detail)}</td></tr>`).join("")}</tbody></table></div>`;
  }

  function renderLungAppCard(response) {
    const data = response?.datas || {};
    const profile = data.profile || {};
    const runtime = data.runtime || {};
    const processes = data.processes || [];
    const logs = data.logs || [];
    const detection = state.lungDetection || data.detection || {};
    const processCandidates = detection.processCandidates || [];
    const logCandidates = detection.logCandidates || [];
    const versionCandidates = detection.versionCandidates || [];
    return `<section class="section-block section-gap"><div class="section-head"><div><h2>分割服务接入配置</h2><p>程序启动时会先自动尝试识别跨模态影像分割服务的候选进程、版本文件和日志路径；这里也支持你在前端手动修正并重新识别。</p></div><span class="status ${statusClass(runtime.status)}">${escapeHtml(runtime.status || "unknown")}</span></div><div class="mini-grid mini-grid-overview">${miniCards([{ label: "服务名称", value: profile.appName || "跨模态影像分割服务", hint: "可在配置文件中修改" }, { label: "实例数", value: runtime.instanceCount ?? 0, hint: `可用日志 ${runtime.availableLogCount ?? 0} 个` }, { label: "当前版本", value: runtime.version || "-", hint: runtime.versionSource || "-" }, { label: "监控时间", value: runtime.monitoredAt || "-", hint: profile.processPattern || "-" }])}</div><div class="workspace-grid workspace-grid-main section-gap-sm"><article class="workspace-card"><div class="detail-title">服务接入参数</div><div class="config-form"><label class="form-field"><span>服务名称</span><input data-lung-field="appName" value="${escapeHtml(profile.appName || "")}"></label><label class="form-field"><span>进程匹配</span><input data-lung-field="processPattern" value="${escapeHtml(profile.processPattern || "")}"></label><label class="form-field"><span>版本文件</span><input data-lung-field="versionFile" value="${escapeHtml(profile.versionFile || "")}"></label><label class="form-field"><span>启动命令</span><input data-lung-field="startupCommand" value="${escapeHtml(profile.startupCommand || "")}"></label><label class="form-field form-field-wide"><span>日志路径</span><textarea data-lung-field="logPaths">${escapeHtml((profile.logPaths || []).join("\n"))}</textarea></label><label class="form-field form-field-wide"><span>说明</span><textarea data-lung-field="notes">${escapeHtml(profile.notes || "")}</textarea></label></div><div class="form-actions"><button class="action-btn primary" data-lung-action="save">保存配置</button><button class="action-btn" data-lung-action="autodetect">重新自动识别</button></div>${state.lungProfileMessage ? `<div class="inline-message">${escapeHtml(state.lungProfileMessage)}</div>` : ""}</article><article class="workspace-card"><div class="detail-title">服务进程快照</div>${processes.length ? `<div class="process-list">${processes.map((item) => `<div class="process-item">${escapeHtml(item.summary)}</div>`).join("")}</div>` : `<div class="empty-state">当前没有匹配到分割服务进程，后续可把真实进程名写入配置文件或点“重新自动识别”。</div>`}</article></div><div class="content-grid section-gap-sm">${logs.map((item) => `<article class="source-card"><div class="module-meta"><h3>${escapeHtml(item.path)}</h3><span class="status ${statusClass(item.status)}">${escapeHtml(item.status)}</span></div><p>${escapeHtml(item.preview || "-")}</p></article>`).join("") || `<div class="empty-state">当前没有日志路径配置</div>`}</div>${detection.summary ? `<section class="section-block section-gap-sm auto-detect-panel"><div class="section-head"><div><h2>自动识别结果</h2><p>${escapeHtml(detection.summary)}</p></div></div><div class="workspace-grid workspace-grid-main"><article class="workspace-card"><div class="detail-title">候选进程</div>${processCandidates.length ? `<div class="process-list">${processCandidates.map((item) => `<div class="process-item">${escapeHtml(item.summary)}</div>`).join("")}</div>` : `<div class="empty-state">没有找到明显的分割服务候选进程</div>`}</article><article class="workspace-card"><div class="detail-title">候选版本与日志</div><div class="process-list">${versionCandidates.map((item) => `<div class="process-item">${escapeHtml(item.summary)}</div>`).join("") || `<div class="empty-state">没有找到版本文件候选</div>`}${logCandidates.map((item) => `<div class="process-item">${escapeHtml(item.summary)}</div>`).join("") || `<div class="empty-state">没有找到日志路径候选</div>`}</div></article></div></section>` : ""}</section>`;
  }

  function renderLogSources(sources) {
    if (!(sources || []).length) return `<div class="empty-state">暂无日志源信息</div>`;
    return sources.map((item) => `<article class="source-card"><div class="module-meta"><h3>${escapeHtml(item.name)}</h3><span class="status ${statusClass(item.status)}">${escapeHtml(item.status)}</span></div><p>${escapeHtml(item.description)}</p><div class="source-foot"><span>${escapeHtml(item.path)}</span><strong>${escapeHtml(item.count)} lines</strong></div></article>`).join("");
  }

  function renderIssues(issues) {
    if (!(issues || []).length) return `<div class="empty-state">当前没有检测到明显异常条目</div>`;
    return issues.map((item) => `<article class="issue-card"><div class="issue-head"><span class="status ${statusClass(item.level)}">${escapeHtml(item.level)}</span><span class="subtle">${escapeHtml(item.source)}</span></div><p>${escapeHtml(item.line)}</p></article>`).join("");
  }

  function renderRecentLogs(recent) {
    if (!(recent || []).length) return `<div class="empty-state">暂无最近日志</div>`;
    return `<div class="table-wrap"><table class="data-table"><thead><tr><th>来源</th><th>等级</th><th>内容</th></tr></thead><tbody>${recent.map((item) => `<tr><td>${escapeHtml(item.source)}</td><td><span class="status ${statusClass(item.level)}">${escapeHtml(item.level)}</span></td><td class="log-line-cell">${escapeHtml(item.line)}</td></tr>`).join("")}</tbody></table></div>`;
  }

  function renderUpgradeChannels(channels) {
    if (!(channels || []).length) return `<div class="empty-state">暂无升级通道信息</div>`;
    return channels.map((item) => `<article class="channel-card"><div class="service-meta"><h3>${escapeHtml(item.name)}</h3><span class="status ${statusClass(item.status)}">${escapeHtml(item.status)}</span></div><p>${escapeHtml(item.description)}</p><div class="channel-entry">${escapeHtml(item.entry)}</div></article>`).join("");
  }

  function upgradeActionLabel(action) {
    const labels = {
      "remote-upgrade": "模型包更新",
      "serial-upgrade": "接口检测",
      "collect-logs": "归档处理日志",
      "restart-service": "重启分割服务",
      "record-validation": "记录验证",
      "record-baseline": "标记基线",
      "record-patrol": "记录巡检"
    };
    return labels[action] || action;
  }

  function renderUpgradeTasks(tasks) {
    if (!(tasks || []).length) return `<div class="empty-state">当前还没有升级或维护任务记录</div>`;
    return [...tasks].reverse().slice(0, 8).map((item) => `<article class="task-card"><div class="service-meta"><strong>${escapeHtml(upgradeActionLabel(item.action))}</strong><span class="status ${statusClass(item.status)}">${escapeHtml(item.status)}</span></div><div class="record-meta">${escapeHtml(item.time)} · ${escapeHtml(item.channel)} · ${escapeHtml(item.target)}</div><p>${escapeHtml(item.summary)}</p></article>`).join("");
  }

  function renderTraceCategories(categories) {
    if (!(categories || []).length) return `<div class="empty-state">当前还没有追溯分类统计</div>`;
    return categories.map((item) => `<article class="category-card"><div class="module-meta"><h3>${escapeHtml(item.name)}</h3><span class="status ${statusClass(item.status)}">${escapeHtml(item.status)}</span></div><div class="record-meta">${escapeHtml(item.lastTime || "-")}</div><p>累计 ${escapeHtml(item.count ?? 0)} 条，最近结果 ${escapeHtml(item.lastResult || "-")}</p></article>`).join("");
  }

  function renderTraceAssets(assets) {
    if (!(assets || []).length) return `<div class="empty-state">当前没有追溯资产信息</div>`;
    return assets.map((item) => `<article class="source-card"><div class="module-meta"><h3>${escapeHtml(item.name)}</h3><span class="status ${statusClass(item.status)}">${escapeHtml(item.status)}</span></div><p>${escapeHtml(item.detail)}</p><div class="source-foot"><span>${escapeHtml(item.path)}</span></div></article>`).join("");
  }

  function renderTraceRecords(records) {
    if (!(records || []).length) return `<div class="empty-state">当前还没有追溯时间线</div>`;
    return records.map((item) => `<article class="record-card"><div class="record-meta">${escapeHtml(item.time)} · ${escapeHtml(item.category)} · ${escapeHtml(item.result)}</div><strong>${escapeHtml(item.content)}</strong></article>`).join("");
  }

  function renderCheckpoints(checkpoints) {
    if (!(checkpoints || []).length) return `<div class="empty-state">当前还没有运行检查点</div>`;
    return checkpoints.map((item) => `<article class="mini-card"><div class="module-meta"><div class="label">${escapeHtml(item.title)}</div><span class="status ${statusClass(item.status)}">${escapeHtml(item.status)}</span></div><div class="value">${escapeHtml(item.value || "-")}</div><div class="subtle">${escapeHtml(item.detail || "")}</div></article>`).join("");
  }

  function renderHeader(navItems, node) {
    return `<aside class="app-header"><div class="app-header-main"><div class="brand-block"><div class="brand-chip">${escapeHtml(config.projectCode || "edge_cloud_medseg")}</div><div class="brand-copy"><h1>${escapeHtml(config.projectName || "影枢智析：跨模态医学影像分割与诊断报告系统")}</h1><p>围绕多模态影像的导入、推理、日志、升级和追溯做统一运维。</p></div></div><div class="sidebar-node-card"><span>本机运行节点</span><strong>${escapeHtml(node.nodeId || "-")}</strong><small>${escapeHtml(node.primaryIp || "我该凶的 · 192.168.1.100")}</small></div></div><nav class="top-nav" aria-label="模块导航">${navItems.map((item) => `<button class="top-nav-item ${item.key === state.activeView ? "top-nav-item-active" : ""}" data-view="${escapeHtml(item.key)}"><span class="nav-copy"><strong>${escapeHtml(item.label)}</strong><small>${escapeHtml(item.hint)}</small></span>${renderStatusBadge(item.status || "ready")}</button>`).join("")}</nav></aside>`;
  }

  function renderTopbar(node) {
    const meta = viewMeta(state.activeView);
    return `<section class="workspace-hero"><div class="workspace-hero-copy"><div class="eyebrow">当前模块</div><h2>${escapeHtml(meta[0])}</h2><p>${escapeHtml(meta[1])}</p></div><div class="workspace-hero-side"><div class="header-actions"><button class="header-btn header-btn-primary" data-action="refresh">刷新模块</button><button class="header-btn" data-action="heartbeat">写入节点心跳</button></div><div class="workspace-status">${renderStatusBadge(node.healthStatus || "unknown")}</div><div class="workspace-tip">${escapeHtml(state.actionMessage || node.healthSummary || "准备就绪")}</div></div></section>`;
  }

  function renderOverview(summary, snapshot) {
    const node = snapshot.node || {};
    const currentCase = state.caseSummary?.datas?.currentCase;
    return `<section class="hero-panel"><div class="hero-panel-copy"><div class="eyebrow">2026 人工智能实践赛作品</div><h2>影枢智析：跨模态医学影像分割与诊断报告系统</h2><p>以 Linux 边缘推理节点为核心，围绕多模态脑肿瘤影像导入、标准化预处理、自动分割、量化分析、云端协同与结果追踪构建一体化医学产品界面。</p><div class="hero-actions"><button class="header-btn header-btn-primary" data-view-jump="node">开始病例导入</button><button class="header-btn" data-view-jump="upgrade">进入自动分割</button></div></div><div class="hero-panel-facts">${miniCards([{ label: "节点编号", value: node.nodeId || "-", hint: "当前推理节点唯一标识", code: true }, { label: "模型版本", value: node.softwareVersion || "-", hint: "当前分割模型运行版本" }, { label: "当前病例", value: currentCase?.caseName || "-", hint: currentCase?.caseId || "尚未上传病例" }, { label: "节点健康", value: node.healthStatus || "unknown", hint: node.healthSummary || "-" }])}</div></section><section class="section-block"><div class="section-head"><div><h2>核心功能流程</h2><p>以下 7 个流程直接对应文档中的系统功能，从病例导入一路贯穿到量化报告与数据管理。</p></div></div><div class="process-grid">${renderCoreFlowCards()}</div></section><section class="section-block"><div class="section-head"><div><h2>当前可运行能力</h2><p>将现有 Linux 原型能力折叠成产品级摘要，便于理解当前页面所承接的工作区。</p></div></div><div class="capability-grid">${renderCapabilityCards(summary.modules || [])}</div></section>`;
  }

  function renderCaseUploadWorkspace() {
    const draft = state.caseUploadDraft || createCaseUploadDraft();
    const selectedCount = countSelectedModalities(draft);
    const missingModalities = getMissingModalities(draft);
    const canSubmit = Boolean(draft.caseName.trim()) && selectedCount === CASE_MODALITY_SPECS.length && !state.caseUploadSubmitting;

    return `<article class="workspace-card"><div class="detail-title">新建病例</div><p class="card-helper">参考作品报告中的四种核心模态设计：T1 负责解剖基准，T1C 强调增强肿瘤核心，T2 描述水肿范围，FLAIR 精细勾勒浸润边界。支持上传 PNG/JPG 演示图，也支持负责人提供的 NPZ 切片文件；NPZ 会在推理时直接读取 image/label 数组。</p><div class="mini-grid mini-grid-logs case-upload-summary">${miniCards([{ label: "已选择模态", value: `${selectedCount} / 4`, hint: selectedCount === 4 ? "已满足联合分析输入条件" : `待补齐 ${missingModalities.join("、") || "无"}` }, { label: "病例名称", value: draft.caseName || "-", hint: "病例名称为必填项" }, { label: "患者编号", value: draft.patientId || "-", hint: "患者编号可选，用于索引检索" }, { label: "提交方式", value: "统一入口顺序提交", hint: "页面一次确认，内部按 T1/T1C/T2/FLAIR 顺序稳定上传" }])}</div><div class="config-form section-gap-sm"><label class="form-field"><span>病例名称</span><input data-case-field="caseName" value="${escapeHtml(draft.caseName)}" placeholder="如：BraTS_case_001"></label><label class="form-field"><span>患者编号</span><input data-case-field="patientId" value="${escapeHtml(draft.patientId)}" placeholder="可选"></label></div><div class="case-upload-grid section-gap-sm">${CASE_MODALITY_SPECS.map((item) => { const slot = draft.modalities[item.key] || createEmptyCaseUploadSlot(); const isReady = Boolean(slot.file); return `<article class="case-upload-card"><div class="case-upload-head"><div><h3>${item.name}</h3><p>${escapeHtml(item.detail)}</p></div>${renderStatusBadge(isReady ? "ready" : "missing")}</div><div class="case-upload-preview">${slot.previewUrl ? `<img class="case-upload-image" src="${slot.previewUrl}" alt="${item.name} preview">` : `<div class="case-upload-placeholder"><strong>${item.name}</strong><span>${slot.fileName?.toLowerCase().endsWith(".npz") ? "NPZ 切片已选择，推理时直接读取 image/label 数组" : "上传图片后可预览；NPZ 文件会显示文件名"}</span></div>`}</div><div class="case-upload-meta"><strong>${escapeHtml(slot.fileName || "尚未选择文件")}</strong><span>${escapeHtml(slot.file ? `${formatBytes(slot.fileSize)} · ${slot.mimeType || (slot.fileName?.toLowerCase().endsWith(".npz") ? "application/npz" : "image/*")}` : "支持 PNG / JPG / JPEG / NPZ")}</span></div><div class="case-upload-actions"><input class="case-upload-input" data-case-file-input="${item.key}" type="file" accept="image/png,image/jpeg,.npz"><button class="action-btn" type="button" data-case-file-trigger="${item.key}">${slot.file ? `替换 ${item.name}` : `选择 ${item.name}`}</button>${slot.file ? `<button class="action-btn" type="button" data-case-file-clear="${item.key}">移除</button>` : ""}</div></article>`; }).join("")}</div><div class="form-actions section-gap-sm"><button class="action-btn primary" data-case-action="upload" ${canSubmit ? "" : "disabled"}>${state.caseUploadSubmitting ? "上传中..." : "上传四模态病例"}</button>${selectedCount ? `<button class="action-btn" type="button" data-case-draft-action="reset">清空已选</button>` : ""}</div>${!draft.caseName.trim() ? `<div class="inline-message warning">请先填写病例名称，再上传完整的 4 个核心模态。</div>` : ""}${selectedCount > 0 && selectedCount < CASE_MODALITY_SPECS.length ? `<div class="inline-message warning">当前仅选择 ${selectedCount} / 4 个模态，系统将在四张图齐全后才允许上传。</div>` : ""}${state.caseMessage ? `<div class="inline-message">${escapeHtml(state.caseMessage)}</div>` : ""}</article>`;
  }

  function renderCurrentCaseSummary(currentCase, cases) {
    const hasCases = (cases || []).length > 0;
    const body = currentCase ? `<div class="detail-list"><div><span>病例 ID</span><strong>${escapeHtml(currentCase.caseId || "-")}</strong></div><div><span>病例名称</span><strong>${escapeHtml(currentCase.caseName || "-")}</strong></div><div><span>患者编号</span><strong>${escapeHtml(currentCase.patientId || "-")}</strong></div><div><span>上传状态</span><strong>${escapeHtml(currentCase.uploadStatus || "-")}</strong></div><div><span>预处理状态</span><strong>${escapeHtml(currentCase.preprocessStatus || "-")}</strong></div><div><span>模态就绪</span><strong>${escapeHtml(currentCase.modalitiesReady || 0)} / 4</strong></div></div>` : `<div class="empty-state">当前还没有上传病例。</div>`;
    const actions = hasCases ? `<div class="form-actions section-gap-sm"><button class="action-btn" type="button" data-maint-action="clear-cases">清空全部病例</button></div><div class="inline-message warning">清空后会删除已上传病例、处理结果以及当前病例索引。</div>` : "";
    return `${body}${actions}`;
  }

  function renderCurrentCaseModalities(caseId, modalities) {
    return CASE_MODALITY_SPECS.map((spec) => {
      const item = modalities[spec.name] || {};
      const previewUrl = item.previewUrl || "";
      return `<article class="content-card case-modality-card"><div class="module-meta"><h3>${spec.name}</h3>${renderStatusBadge(item.status || "missing")}</div><div class="case-modality-preview">${previewUrl ? `<img class="case-modality-image" src="${escapeHtml(previewUrl)}" alt="${escapeHtml(spec.name)} uploaded">` : `<div class="case-upload-placeholder compact"><strong>${spec.name}</strong><span>尚未上传该模态</span></div>`}</div><p>${escapeHtml(item.clientFilename || item.fileName || "尚未上传")}</p><div class="card-foot"><span>${escapeHtml(item.width || 0)} x ${escapeHtml(item.height || 0)}</span><span>${escapeHtml(caseId || "-")}</span></div></article>`;
    }).join("");
  }

  function renderNodePage(snapshot, servicesResponse, lungAppResponse) {
    const node = snapshot.node || {};
    const resources = snapshot.resources || {};
    const metrics = snapshot.metrics || [];
    const interfaces = snapshot.interfaces || [];
    const services = servicesResponse?.datas?.services || [];
    const currentCase = state.caseSummary?.datas?.currentCase;
    const cases = state.caseSummary?.datas?.cases || [];
    const modalities = currentCase?.modalities || {};
    const preprocessStatus = currentCase?.preprocessStatus || "waiting";
    return `<section class="section-block"><div class="section-head"><div><h2>影像导入与预处理</h2><p>按 T1 / T1C / T2 / FLAIR 四个槽位联合上传当前病例图像，并在同一工作台完成基础预处理检查与状态回写。</p></div>${renderStatusBadge(preprocessStatus)}</div><div class="workspace-grid workspace-grid-main">${renderCaseUploadWorkspace()}<article class="workspace-card"><div class="detail-title">当前病例摘要</div>${renderCurrentCaseSummary(currentCase, cases)}</article></div></section><section class="section-block section-gap"><div class="section-head"><div><h2>当前病例模态</h2><p>展示 4 个模态是否齐全、基础尺寸信息以及上传后的实际影像预览。</p></div>${currentCase ? `<button class="action-btn" type="button" data-case-action="clear-current">清除当前病例</button>` : ""}</div><div class="content-grid">${renderCurrentCaseModalities(currentCase?.caseId || "", modalities)}</div></section><section class="section-block section-gap"><div class="section-head"><div><h2>推理节点与服务</h2><p>保留 Linux 推理节点环境、网络接口和分割服务接入配置，作为业务原型底层支撑。</p></div></div><div class="metric-grid">${renderMetrics(metrics)}</div><div class="detail-grid section-gap-sm"><article class="detail-card"><div class="detail-title">推理节点档案</div><div class="detail-list"><div><span>系统版本</span><strong>${escapeHtml(node.distro || "-")}</strong></div><div><span>内核</span><strong>${escapeHtml(node.kernel || "-")}</strong></div><div><span>架构</span><strong>${escapeHtml(node.arch || "-")}</strong></div><div><span>CPU 型号</span><strong>${escapeHtml(node.cpuModel || "-")}</strong></div><div><span>CPU 核心</span><strong>${escapeHtml(node.cpuCores || "-")}</strong></div><div><span>模型版本</span><strong>${escapeHtml(node.softwareVersion || "-")}</strong></div></div></article><article class="detail-card"><div class="detail-title">网络接口</div>${renderInterfaces(interfaces)}</article></div><section class="section-block section-gap-sm"><div class="section-head"><div><h2>关键服务状态</h2><p>通过进程、设备和文件系统三类来源展示影像分割系统关键组成状态。</p></div></div>${renderServices(services)}</section></section>${renderLungAppCard(lungAppResponse)}<section class="section-block section-gap"><div class="section-head"><div><h2>病例索引</h2><p>展示当前已保存的病例索引，便于切换和后续推理。</p></div></div><div class="content-grid content-grid-tight">${cases.length ? cases.map((item) => `<article class="content-card"><div class="module-meta"><h3>${escapeHtml(item.caseName || item.caseId)}</h3>${renderStatusBadge(item.inferenceStatus || "waiting")}</div><p>${escapeHtml(item.caseId || "-")}</p><div class="card-foot"><span>模态就绪 ${escapeHtml(item.modalitiesReady || 0)} / 4</span></div></article>`).join("") : `<div class="empty-state">当前还没有病例索引。</div>`}</div></section>`;
  }

  function getRecon3DViews(views) {
    const map = Object.fromEntries((views || []).map((item) => [item.name, item]));
    return {
      axial: map.axial || {},
      coronal: map.coronal || {},
      sagittal: map.sagittal || {}
    };
  }

  function renderRecon3DPlane(view, planeKey, label) {
    if (!view?.originUrl) {
      return `<div class="recon3d-plane recon3d-plane-${planeKey}"><div class="case-upload-placeholder compact"><strong>${escapeHtml(label)}</strong><span>当前切面结果尚未生成</span></div></div>`;
    }
    return `<div class="recon3d-plane recon3d-plane-${planeKey}"><img class="recon3d-plane-image" src="${escapeHtml(view.originUrl)}" alt="${escapeHtml(label)} 原图"><img class="recon3d-plane-image recon3d-plane-mask" src="${escapeHtml(view.maskUrl || "")}" alt="${escapeHtml(label)} 掩膜"><span class="recon3d-plane-badge">${escapeHtml(label)}</span></div>`;
  }

  function renderRecon3DSection(views) {
    const reconViews = getRecon3DViews(views);
    const readyCount = Object.values(reconViews).filter((item) => item.originUrl && item.maskUrl).length;
    const { rotateX, rotateY, scale } = state.recon3D;
    const summaryCards = miniCards([
      { label: "重建状态", value: `${readyCount} / 3`, hint: readyCount === 3 ? "三视图均已载入，可进行空间观察" : "等待三视图结果全部生成" },
      { label: "当前视角", value: `${Math.round(rotateX)}° / ${Math.round(rotateY)}°`, hint: "分别对应俯仰与水平旋转角度" },
      { label: "缩放比例", value: `${Math.round(scale * 100)}%`, hint: "支持滚轮或滑杆缩放" },
      { label: "交互方式", value: "拖拽旋转", hint: "按住模型拖拽旋转，滚轮缩放，支持预设视角" }
    ]);

    return `<section class="section-block"><div class="section-head"><div><h2>三维重建界面</h2><p>融合轴状面、冠状面、矢状面结果，对肿瘤空间分布进行立体化观察，支持旋转、缩放与预设视角切换。</p></div></div><div class="workspace-grid workspace-grid-main recon3d-layout"><article class="workspace-card"><div class="detail-title">三维重建视图</div><div class="recon3d-stage" data-recon3d-stage><div class="recon3d-scene"><div class="recon3d-volume" data-recon3d-volume style="--recon-rotate-x:${rotateX}deg; --recon-rotate-y:${rotateY}deg; --recon-scale:${scale};"><div class="recon3d-shell recon3d-shell-front"></div><div class="recon3d-shell recon3d-shell-back"></div><div class="recon3d-shell recon3d-shell-left"></div><div class="recon3d-shell recon3d-shell-right"></div><div class="recon3d-shell recon3d-shell-top"></div><div class="recon3d-shell recon3d-shell-bottom"></div>${renderRecon3DPlane(reconViews.axial, "axial", "轴状面")}${renderRecon3DPlane(reconViews.coronal, "coronal", "冠状面")}${renderRecon3DPlane(reconViews.sagittal, "sagittal", "矢状面")}</div></div><div class="recon3d-hint">按住模型区域拖拽旋转，滚轮缩放，右侧可切换预设观察视角。</div></div></article><article class="workspace-card"><div class="detail-title">重建控制台</div><div class="mini-grid mini-grid-logs recon3d-summary">${summaryCards}</div><div class="recon3d-controls section-gap-sm"><label class="form-field"><span>俯仰角</span><input data-recon3d-range="x" type="range" min="-70" max="70" step="1" value="${rotateX}"></label><label class="form-field"><span>水平角</span><input data-recon3d-range="y" type="range" min="-180" max="180" step="1" value="${rotateY}"></label><label class="form-field form-field-wide"><span>缩放</span><input data-recon3d-range="scale" type="range" min="0.8" max="1.6" step="0.01" value="${scale}"></label></div><div class="action-grid section-gap-sm"><button class="action-btn" type="button" data-recon3d-preset="axial">轴位</button><button class="action-btn" type="button" data-recon3d-preset="coronal">冠位</button><button class="action-btn" type="button" data-recon3d-preset="sagittal">矢状</button><button class="action-btn primary" type="button" data-recon3d-preset="reset">重置视角</button></div><div class="detail-list section-gap-sm"><div><span>轴状面</span><strong>${reconViews.axial.originUrl ? "已加载" : "等待生成"}</strong></div><div><span>冠状面</span><strong>${reconViews.coronal.originUrl ? "已加载" : "等待生成"}</strong></div><div><span>矢状面</span><strong>${reconViews.sagittal.originUrl ? "已加载" : "等待生成"}</strong></div><div><span>重建说明</span><strong>支持立体观察与多角度审阅</strong></div></div></article></div></section>`;
  }

  function renderLogsPage(logData) {
    const vis = state.visualization?.datas || {};
    const views = vis.views || [];
    const summary = state.logs?.datas?.summary || {};
    return `${renderRecon3DSection(views)}<section class="section-block section-gap"><div class="section-head"><div><h2>多维结果可视化</h2><p>每次执行病例推理都会追加一张结果图，历史结果会保留在旁边，便于对比不同模型或不同模态的分割效果。</p></div></div><div class="content-grid">${views.length ? views.map(renderVisualizationCard).join("") : `<div class="empty-state">当前还没有可视化结果。</div>`}</div></section><section class="section-block section-gap"><div class="section-head"><div><h2>过程质控补充</h2><p>保留关键日志快照用于定位预处理和推理失败原因。</p></div><button class="action-btn" data-toggle="logs">${state.showRecentLogs ? "收起最近日志" : "展开最近日志"}</button></div><div class="mini-grid mini-grid-logs">${miniCards([{ label: "日志源", value: summary.sourceCount || 0, hint: "已纳入快照的来源数量" }, { label: "异常条目", value: summary.issueCount || 0, hint: "warning / error / critical" }, { label: "错误条目", value: summary.errorCount || 0, hint: "error 等级" }, { label: "告警条目", value: summary.warningCount || 0, hint: "warning 等级" }])}</div><div class="content-grid content-grid-tight section-gap-sm">${renderIssues((state.logs?.datas?.issues) || [])}</div>${state.showRecentLogs ? `<div class="section-gap-sm">${renderRecentLogs((state.logs?.datas?.recent) || [])}</div>` : `<div class="empty-state section-gap-sm">最近日志已折叠，点击右上角按钮再展开查看。</div>`}</section>`;
  }

  function applyRecon3DState(root = app) {
    const volume = root.querySelector("[data-recon3d-volume]");
    if (!volume) return;
    const { rotateX, rotateY, scale } = state.recon3D;
    volume.style.setProperty("--recon-rotate-x", `${rotateX}deg`);
    volume.style.setProperty("--recon-rotate-y", `${rotateY}deg`);
    volume.style.setProperty("--recon-scale", `${scale}`);
    root.querySelector('[data-recon3d-range="x"]') && (root.querySelector('[data-recon3d-range="x"]').value = String(rotateX));
    root.querySelector('[data-recon3d-range="y"]') && (root.querySelector('[data-recon3d-range="y"]').value = String(rotateY));
    root.querySelector('[data-recon3d-range="scale"]') && (root.querySelector('[data-recon3d-range="scale"]').value = String(scale));
    const valueCells = root.querySelectorAll(".recon3d-summary .value");
    if (valueCells[1]) valueCells[1].textContent = `${Math.round(rotateX)}° / ${Math.round(rotateY)}°`;
    if (valueCells[2]) valueCells[2].textContent = `${Math.round(scale * 100)}%`;
  }

  function setRecon3DPreset(preset) {
    if (preset === "axial") {
      state.recon3D = { rotateX: -78, rotateY: 0, scale: 1.08 };
    } else if (preset === "coronal") {
      state.recon3D = { rotateX: 0, rotateY: 0, scale: 1.08 };
    } else if (preset === "sagittal") {
      state.recon3D = { rotateX: 0, rotateY: 90, scale: 1.08 };
    } else {
      state.recon3D = { rotateX: -18, rotateY: 32, scale: 1 };
    }
  }

  function renderVisualizationCard(item) {
    const title = item.label || item.name;
    const meta = [item.createdAt, item.maskFile || item.processedFile].filter(Boolean).join(" · ");
    const imageBody = item.processedUrl
      ? `<div class="view-stack"><div class="view-canvas"><img class="view-image" src="${escapeHtml(item.processedUrl)}" alt="${escapeHtml(item.name)} processed"></div></div>`
      : item.originUrl
        ? `<div class="view-stack"><div class="view-canvas"><img class="view-image" src="${escapeHtml(item.originUrl)}" alt="${escapeHtml(item.name)} origin"><img class="view-image view-mask" src="${escapeHtml(item.maskUrl)}" alt="${escapeHtml(item.name)} mask"></div></div>`
        : `<div class="empty-state">当前视图结果尚未生成。</div>`;
    const body = item.labelUrl
      ? `<div class="view-comparison"><div><div class="view-comparison-title">预测结果</div>${imageBody}</div><div><div class="view-comparison-title">标注 label</div><div class="view-stack"><div class="view-canvas"><img class="view-image" src="${escapeHtml(item.labelUrl)}" alt="${escapeHtml(item.name)} label"></div></div></div></div>`
      : imageBody;
    return `<article class="content-card"><div class="module-meta"><h3>${escapeHtml(title)}</h3>${renderStatusBadge(item.status)}</div>${body}${meta ? `<div class="card-foot"><span>${escapeHtml(meta)}</span></div>` : ""}</article>`;
  }

  function bindRecon3DInteractions() {
    const stage = app.querySelector("[data-recon3d-stage]");
    const volume = app.querySelector("[data-recon3d-volume]");
    if (!stage || !volume) return;

    const onDragStart = (event) => {
      event.preventDefault();
      const startX = event.clientX;
      const startY = event.clientY;
      const originX = state.recon3D.rotateX;
      const originY = state.recon3D.rotateY;

      const onMove = (moveEvent) => {
        const dx = moveEvent.clientX - startX;
        const dy = moveEvent.clientY - startY;
        state.recon3D.rotateY = clamp(originY + dx * 0.45, -180, 180);
        state.recon3D.rotateX = clamp(originX - dy * 0.3, -75, 75);
        applyRecon3DState();
      };

      const onUp = () => {
        window.removeEventListener("pointermove", onMove);
        window.removeEventListener("pointerup", onUp);
      };

      window.addEventListener("pointermove", onMove);
      window.addEventListener("pointerup", onUp);
    };

    stage.addEventListener("pointerdown", onDragStart);
    stage.addEventListener("wheel", (event) => {
      event.preventDefault();
      state.recon3D.scale = clamp(state.recon3D.scale + (event.deltaY > 0 ? -0.05 : 0.05), 0.8, 1.6);
      applyRecon3DState();
    }, { passive: false });

    app.querySelectorAll("[data-recon3d-range]").forEach((input) => {
      input.addEventListener("input", () => {
        const mode = input.getAttribute("data-recon3d-range");
        const nextValue = Number(input.value);
        if (mode === "x") state.recon3D.rotateX = clamp(nextValue, -75, 75);
        if (mode === "y") state.recon3D.rotateY = clamp(nextValue, -180, 180);
        if (mode === "scale") state.recon3D.scale = clamp(nextValue, 0.8, 1.6);
        applyRecon3DState();
      });
    });

    app.querySelectorAll("[data-recon3d-preset]").forEach((button) => {
      button.addEventListener("click", () => {
        setRecon3DPreset(button.getAttribute("data-recon3d-preset"));
        applyRecon3DState();
      });
    });

    applyRecon3DState();
  }

  function renderUpgradePage(upgradeData) {
    const runtime = state.runtimeConfig?.datas?.config || {};
    const availableModels = state.runtimeConfig?.datas?.availableImageModels || runtime.availableImageModels || [];
    const modelOptions = runtimeModelOptions(availableModels);
    const hasSelectedModel = Boolean(runtime.selectedImageModel);
    return `<section class="section-block"><div class="section-head"><div><h2>自动分割与推理执行</h2><p>读取当前病例四模态输入，选择要处理的对应模态，并调用 PyTorch 脚本生成该模态的分割结果。</p></div></div><div class="workspace-grid workspace-grid-main"><article class="workspace-card"><div class="detail-title">模型与处理配置</div><div class="config-form"><label class="form-field"><span>选择对应模态</span><select data-runtime-field="selectedImageModel"><option value="">请选择对应模态</option>${modelOptions.map((item) => `<option value="${escapeHtml(item.value)}" ${item.value === runtime.selectedImageModel ? "selected" : ""}>${escapeHtml(item.label)}</option>`).join("")}</select></label><label class="form-field"><span>模型目录</span><input data-runtime-field="imageModelDir" value="${escapeHtml(runtime.imageModelDir || "runtime/pytorch_models")}"></label><label class="form-field form-field-wide"><span>处理脚本</span><input data-runtime-field="processorScript" value="${escapeHtml(runtime.processorScript || "scripts/model_processors/pth_brain_tumor_infer.py")}"></label><label class="form-field"><span>工作目录</span><input data-runtime-field="workDir" value="${escapeHtml(runtime.workDir || ".")}"></label><label class="form-field"><span>输出目录名</span><input data-runtime-field="outputRoot" value="${escapeHtml(runtime.outputRoot || "output")}"></label><label class="form-field"><span>超时时间(秒)</span><input data-runtime-field="timeoutSec" value="${escapeHtml(runtime.timeoutSec || 60)}"></label></div><div class="form-actions"><button class="action-btn" data-runtime-action="refresh-models">刷新模型列表</button><button class="action-btn" data-runtime-action="save">保存推理配置</button><button class="action-btn primary" data-runtime-action="run" ${!hasSelectedModel ? "disabled" : ""}>执行病例推理</button></div>${!availableModels.length ? `<div class="inline-message warning">当前模型目录下没有可用的 .pth 模型，执行推理前请先把模型文件放到本地模型目录。</div>` : ""}${state.runtimeMessage ? `<div class="inline-message">${escapeHtml(state.runtimeMessage)}</div>` : ""}</article><article class="workspace-card"><div class="detail-title">任务与维护动作</div><div class="mini-grid mini-grid-logs">${miniCards([{ label: "任务总数", value: upgradeData.summary?.totalCount || 0, hint: "累计模型更新和维护任务" }, { label: "完成任务", value: upgradeData.summary?.completedCount || 0, hint: "completed" }, { label: "等待处理", value: upgradeData.summary?.waitingCount || 0, hint: "waiting" }, { label: "失败任务", value: upgradeData.summary?.failedCount || 0, hint: "failed" }])}</div><div class="detail-list section-gap-sm"><div><span>当前对应模态</span><strong>${escapeHtml(modalityLabelFromModel(runtime.selectedImageModel || ""))}</strong></div><div><span>处理脚本</span><strong>${escapeHtml(runtime.processorScript || "未配置")}</strong></div><div><span>模型目录</span><strong>${escapeHtml(runtime.imageModelDir || "runtime/pytorch_models")}</strong></div><div><span>运行方式</span><strong>Python + PyTorch + 单模态推理</strong></div></div><div class="action-grid section-gap-sm"><button class="action-btn" data-maint-action="remote-upgrade">模型包更新</button><button class="action-btn" data-maint-action="serial-upgrade">接口检测</button><button class="action-btn" data-maint-action="collect-logs">归档处理日志</button><button class="action-btn" data-maint-action="restart-service">重启分割服务</button></div></article></div></section><section class="section-block section-gap"><div class="section-head"><div><h2>最近任务</h2><p>这里只展示模型更新、推理执行与分割服务维护任务。</p></div></div><div class="content-grid content-grid-tight">${renderUpgradeTasks(upgradeData.tasks || [])}</div>${state.lastActionOutput ? `<div class="log-box">${escapeHtml(state.lastActionOutput)}</div>` : ""}</section>`;
  }

  function renderTracePage(traceData) {
    const report = state.report?.datas || {};
    const metrics = report.metrics || {};
    const currentCase = state.caseSummary?.datas?.currentCase || {};
    const review = report.review || { status: currentCase.reviewStatus || "-", note: "-", time: "-" };
    const exportable = hasExportableReport(report);
    const exportControls = `<div class="form-actions"><button class="action-btn" type="button" data-report-export="docx" ${exportable ? "" : "disabled"}>导出 Word</button><button class="action-btn" type="button" data-report-export="txt" ${exportable ? "" : "disabled"}>导出 TXT</button><button class="action-btn" type="button" data-report-export="json" ${exportable ? "" : "disabled"}>导出 JSON</button></div>`;
    return `<section class="section-block"><div class="section-head"><div><h2>量化分析与报告生成</h2><p>读取固定 metrics.json 中的脑肿瘤指标，并生成结构化报告摘要。</p></div>${exportControls}</div><div class="content-grid">${["enhancing_tumor_volume","edema_volume","necrotic_core_volume","total_tumor_volume","max_diameter","boundary_irregularity"].map((key) => `<article class="content-card"><div class="detail-title">${escapeHtml(key)}</div><div class="value">${escapeHtml(metrics[key] ?? "-")}</div></article>`).join("")}</div>${report.exportText ? `<div class="log-box section-gap-sm">${escapeHtml(report.exportText)}</div>` : `<div class="empty-state section-gap-sm">当前病例尚未生成有效的量化报告。</div>`}${state.reportExportMessage ? `<div class="inline-message section-gap-sm">${escapeHtml(state.reportExportMessage)}</div>` : ""}${!exportable ? `<div class="inline-message warning section-gap-sm">当前病例尚未生成可导出的诊断结果。</div>` : ""}</section><section class="section-block section-gap"><div class="section-head"><div><h2>人工修正与反馈</h2><p>以审核状态和修正备注形成原型级闭环，不做图像级画笔编辑。</p></div></div><div class="workspace-grid workspace-grid-main"><article class="workspace-card"><div class="detail-title">审核修正</div><div class="config-form"><label class="form-field"><span>审核状态</span><select data-review-field="status"><option value="approved">已审核</option><option value="needs_revision">需修正</option><option value="revised">已修正</option></select></label><label class="form-field form-field-wide"><span>修正备注</span><textarea data-review-field="note" placeholder="填写审核说明或修正意见"></textarea></label></div><div class="form-actions"><button class="action-btn primary" data-review-action="save">保存审核记录</button></div>${state.reviewMessage ? `<div class="inline-message">${escapeHtml(state.reviewMessage)}</div>` : ""}</article><article class="workspace-card"><div class="detail-title">当前审核状态</div><div class="detail-list"><div><span>状态</span><strong>${escapeHtml(review.status || "-")}</strong></div><div><span>时间</span><strong>${escapeHtml(review.time || "-")}</strong></div><div><span>备注</span><strong>${escapeHtml(review.note || "-")}</strong></div></div></article></div></section><section class="section-block section-gap"><div class="section-head"><div><h2>报告留痕与检查点</h2><p>保留系统追溯摘要、检查点和历史记录，作为业务原型的底层闭环支撑。</p></div><button class="action-btn" data-toggle="trace">${state.showTraceTimeline ? "收起时间线" : "展开时间线"}</button></div><div class="checkpoint-grid">${renderCheckpoints(traceData.checkpoints || [])}</div><div class="content-grid section-gap-sm">${renderTraceCategories(traceData.categories || [])}</div>${state.showTraceTimeline ? `<div class="record-list section-gap-sm">${renderTraceRecords(traceData.recent || [])}</div>` : `<div class="empty-state section-gap-sm">追溯时间线已折叠，点击右上角按钮再展开查看。</div>`}</section>`;
  }

  function renderAIPage() {
    const apiKey = state.qwenConfig?.api_key || "";
    const lastUpdated = state.qwenConfig?.last_updated || "从未保存";
    const hasApiKey = apiKey && apiKey.length > 0;

    return `<section class="section-block"><div class="section-head"><div><h2>千问 AI 图片分析</h2><p>上传图片并使用千问视觉模型进行智能分析，生成详细的分析报告。</p></div></div><div class="workspace-grid workspace-grid-main"><article class="workspace-card"><div class="detail-title">API Key 配置</div><div class="config-form"><label class="form-field"><span>千问 API Key</span><input type="password" id="qwen-api-key" value="${escapeHtml(apiKey)}" placeholder="输入你的千问 API Key"></label></div><div class="form-actions"><button class="action-btn primary" id="ai-save-config-btn">保存 API Key</button></div>${state.aiConfigMessage ? `<div class="inline-message">${escapeHtml(state.aiConfigMessage)}</div>` : ""}<div class="detail-list"><div><span>密钥状态</span><strong>${hasApiKey ? "已配置" : "未配置"}</strong></div><div><span>最后更新</span><strong>${escapeHtml(lastUpdated)}</strong></div><div><span>存储位置</span><strong>浏览器本地存储</strong></div></div></article><article class="workspace-card"><div class="detail-title">图片上传与分析</div><div class="config-form"><label class="form-field"><span>选择图片</span><input type="file" id="ai-image-input" accept="image/*"></label><label class="form-field form-field-wide"><span>分析提示词（可选）</span><textarea id="ai-prompt-input" placeholder="例如：请分析这张医疗影像，描述其中的异常区域、特征和可能的诊断建议。">请详细分析这张图片的内容，包括场景、对象、颜色、构图等元素。如果是医疗影像，请提供专业的医学分析。</textarea></label></div><div class="form-actions"><button class="action-btn primary" id="ai-analyze-btn" ${!hasApiKey ? "disabled" : ""}>${state.aiAnalysisLoading ? "分析中..." : "开始分析"}</button></div>${state.aiAnalysisMessage ? `<div class="inline-message">${escapeHtml(state.aiAnalysisMessage)}</div>` : ""}${!hasApiKey ? `<div class="inline-message warning">请先配置千问 API Key 才能使用分析功能</div>` : ""}</article></div><div class="workspace-grid workspace-grid-main section-gap"><article class="workspace-card"><div class="detail-title">分析结果</div>${state.aiAnalysisResult ? `<div class="log-box"><pre>${escapeHtml(state.aiAnalysisResult)}</pre></div>` : `<div class="empty-state">${state.aiAnalysisLoading ? "正在分析中，请稍候..." : "请上传图片并点击开始分析"}</div>`}</article><article class="workspace-card"><div class="detail-title">使用说明</div><div class="policy-list"><div><strong>获取 API Key</strong><span>访问 <a href="https://bailian.console.aliyun.com/" target="_blank" rel="noreferrer">阿里云百炼控制台</a> 创建千问 API Key</span></div><div><strong>调用方式</strong><span>浏览器直接请求阿里云百炼 OpenAI 兼容接口，无需后端代理</span></div><div><strong>固定模型</strong><span>当前分析模型固定为 qwen-vl-plus-latest</span></div><div><strong>数据安全</strong><span>API Key 保存在浏览器本地，图片以 data URL 形式直接发送到千问接口</span></div><div><strong>支持的图片格式</strong><span>支持 JPG、PNG、GIF、WebP、BMP 等常见图片格式</span></div><div><strong>分析内容</strong><span>可以分析图片内容、场景、对象、颜色、构图等，支持医疗影像专业分析</span></div></div></article></div></section>`;
  }

  function renderAccountsPage(accounts) {
    const cases = state.caseSummary?.datas?.cases || [];
    return `<section class="section-block"><div class="section-head"><div><h2>数据管理与隐私保护</h2><p>展示角色权限、当前病例索引、访问边界与脱敏导出说明。</p></div></div><div class="workspace-grid workspace-grid-main"><article class="workspace-card"><div class="detail-title">角色权限</div><div class="content-grid content-grid-tight">${accounts.map((item) => `<article class="account-item"><strong>${escapeHtml(item.role)}</strong><div class="cell-subtle">${escapeHtml(item.username)} · ${escapeHtml(item.password)}</div></article>`).join("")}</div></article><article class="workspace-card"><div class="detail-title">病例索引</div>${cases.length ? `<div class="content-grid content-grid-tight">${cases.map((item) => `<article class="content-card"><div class="module-meta"><h3>${escapeHtml(item.caseName || item.caseId)}</h3>${renderStatusBadge(item.reviewStatus || "pending")}</div><p>${escapeHtml(item.caseId || "-")}</p><div class="card-foot"><span>${escapeHtml(item.createdAt || "-")}</span><strong>推理 ${escapeHtml(item.inferenceStatus || "waiting")}</strong></div></article>`).join("")}</div>` : `<div class="empty-state">当前还没有病例索引。</div>`}</article></div><section class="section-block section-gap"><div class="section-head"><div><h2>数据边界与脱敏导出</h2><p>本轮只对结构化元数据做导出说明，不处理图像本体擦除。</p></div></div><div class="policy-list"><div><strong>本地留存</strong><span>病例目录、推理结果、审核记录均保存在本地 Linux 节点。</span></div><div><strong>脱敏导出</strong><span>导出时仅处理结构化病例元数据，不在本轮处理影像像素级脱敏。</span></div><div><strong>审计留痕</strong><span>病例上传、推理执行、审核修正都会写入记录文件，便于后续审计。</span></div></div></section></section>`;
  }

  function renderMain(summary, snapshot) {
    if (state.activeView === "overview") return renderOverview(summary, snapshot);
    if (state.activeView === "node") return renderNodePage(snapshot, state.services, state.lungApp);
    if (state.activeView === "logs") return renderLogsPage(state.logs?.datas || {});
    if (state.activeView === "upgrade") return renderUpgradePage(state.upgrade?.datas || {});
    if (state.activeView === "trace") return renderTracePage(state.trace?.datas || {});
    if (state.activeView === "ai") return renderAIPage();
    return renderAccountsPage(config.defaultAccounts || []);
  }

  function render() {
    const summary = state.summary?.datas || {};
    const snapshot = state.snapshot?.datas || {};
    const node = snapshot.node || {};
    const navItems = getNavItems(summary.modules || []);
    const pageHero = state.activeView === "overview" ? "" : renderTopbar(node);
    app.innerHTML = `<div class="app-shell">${renderHeader(navItems, node)}<div class="app-content"><main class="app-main">${pageHero}${renderMain(summary, snapshot)}</main></div></div>`;
    app.querySelectorAll("[data-view]").forEach((button) => {
      button.addEventListener("click", () => {
        const nextView = button.getAttribute("data-view");
        if (nextView === state.activeView) {
          refreshCurrent({ keepMessage: true }).catch(renderError);
          return;
        }
        window.location.hash = nextView;
      });
    });
    app.querySelectorAll("[data-view-jump]").forEach((button) => {
      button.addEventListener("click", () => {
        const nextView = button.getAttribute("data-view-jump");
        window.location.hash = nextView;
      });
    });
    app.querySelector('[data-action="refresh"]')?.addEventListener("click", () => refreshCurrent({ keepMessage: false }).catch(renderError));
    app.querySelector('[data-action="heartbeat"]')?.addEventListener("click", () => refreshCurrent({ touchHeartbeat: true, keepMessage: false }).catch(renderError));
    app.querySelectorAll("[data-maint-action]").forEach((button) => button.addEventListener("click", () => runMaintenanceAction(button.getAttribute("data-maint-action")).catch(renderError)));
    app.querySelector('[data-case-action="upload"]')?.addEventListener("click", () => uploadCase().catch(renderError));
    app.querySelector('[data-case-action="clear-current"]')?.addEventListener("click", () => clearCurrentCase().catch(renderError));
    app.querySelector('[data-maint-action="clear-cases"]')?.addEventListener("click", () => clearAllCases().catch(renderError));
    app.querySelectorAll("[data-report-export]").forEach((button) => {
      button.addEventListener("click", () => downloadReport(button.getAttribute("data-report-export")).catch(renderError));
    });
    app.querySelectorAll("[data-case-field]").forEach((input) => {
      input.addEventListener("input", () => {
        updateCaseUploadField(input.getAttribute("data-case-field"), input.value);
      });
    });
    app.querySelectorAll("[data-case-file-trigger]").forEach((button) => {
      button.addEventListener("click", () => {
        const key = button.getAttribute("data-case-file-trigger");
        app.querySelector(`[data-case-file-input="${key}"]`)?.click();
      });
    });
    app.querySelectorAll("[data-case-file-input]").forEach((input) => {
      input.addEventListener("change", () => {
        setCaseUploadFile(input.getAttribute("data-case-file-input"), input.files?.[0] || null);
        render();
      });
    });
    app.querySelectorAll("[data-case-file-clear]").forEach((button) => {
      button.addEventListener("click", () => {
        setCaseUploadFile(button.getAttribute("data-case-file-clear"), null);
        render();
      });
    });
    app.querySelector('[data-case-draft-action="reset"]')?.addEventListener("click", () => {
      clearCaseUploadDraft();
      state.caseMessage = "";
      render();
    });
    app.querySelector('[data-runtime-action="refresh-models"]')?.addEventListener("click", () => refreshCurrent({ keepMessage: true }).catch(renderError));
    app.querySelector('[data-runtime-action="save"]')?.addEventListener("click", () => saveRuntimeConfig().catch(renderError));
    app.querySelector('[data-runtime-action="run"]')?.addEventListener("click", () => runInference().catch(renderError));
    app.querySelector('[data-runtime-field="selectedImageModel"]')?.addEventListener("change", () => saveRuntimeConfig().catch(renderError));
    app.querySelector('[data-review-action="save"]')?.addEventListener("click", () => saveReview().catch(renderError));
    app.querySelector('[data-toggle="logs"]')?.addEventListener("click", () => { state.showRecentLogs = !state.showRecentLogs; render(); });
    app.querySelector('[data-toggle="trace"]')?.addEventListener("click", () => { state.showTraceTimeline = !state.showTraceTimeline; render(); });
    app.querySelector('[data-lung-action="save"]')?.addEventListener("click", () => saveLungProfile().catch(renderError));
    app.querySelector('[data-lung-action="autodetect"]')?.addEventListener("click", () => autoDetectLungProfile().catch(renderError));
    bindRecon3DInteractions();
    
    const aiAnalyzeBtn = app.querySelector('#ai-analyze-btn');
    if (aiAnalyzeBtn) {
      aiAnalyzeBtn.addEventListener("click", async () => {
        const imageInput = app.querySelector('#ai-image-input');
        const promptInput = app.querySelector('#ai-prompt-input');
        
        if (!imageInput.files || imageInput.files.length === 0) {
          state.aiAnalysisMessage = "请先选择要分析的图片";
          render();
          return;
        }
        
        try {
          await analyzeImageWithQwen(imageInput.files[0], promptInput.value);
        } catch (error) {
          state.aiAnalysisMessage = `图片分析失败: ${error.message}`;
          render();
        }
      });
    }
    
    const aiSaveConfigBtn = app.querySelector('#ai-save-config-btn');
    if (aiSaveConfigBtn) {
      aiSaveConfigBtn.addEventListener("click", async () => {
        await saveQwenConfig();
      });
    }
  }

  function renderError(error) {
      app.innerHTML = `<div class="app-shell"><div class="app-content"><main class="app-main"><section class="section-block"><div class="section-head"><div><h2>初始化失败</h2><p>影枢智析：跨模态医学影像分割与诊断报告系统接口没有正常返回数据。</p></div></div><div class="log-box">${escapeHtml(String(error))}</div></section></main></div></div>`;
  }

  async function handleRouteChange() {
    await switchView(getViewFromHash(), { keepMessage: true });
  }

  window.addEventListener("beforeunload", clearCaseUploadDraft);
  window.addEventListener("hashchange", () => { handleRouteChange().catch(renderError); });
  handleRouteChange().catch(renderError);
  state.pollTimer = window.setInterval(() => { refreshCurrent({ keepMessage: true }).catch(() => {}); }, 20000);
})();
