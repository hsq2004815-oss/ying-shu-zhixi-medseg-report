window.EDGE_MAINTAIN_CONFIG = {
  projectName: "影枢智析：跨模态医学影像分割与诊断报告系统",
  projectCode: "edge_cloud_medseg",
  apiBase: "/action",
  qwenApiUrl: "https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions",
  defaultAccounts: [
    { username: "radiology_admin", password: "123456", role: "系统管理员" },
    { username: "doctor_viewer", password: "123456", role: "影像科医师" },
    { username: "research_user", password: "123456", role: "科研分析账号" }
  ]
};
