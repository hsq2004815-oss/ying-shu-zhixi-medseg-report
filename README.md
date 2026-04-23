# edge_maintain_prj

这是从原 `goahead_prj` 中抽出来的独立维护工程底座，目标是只服务以下四个模块：

1. 边缘节点管理
2. 日志采集与故障诊断
3. 多通道升级与维护
4. 运行追溯与持续运维

## 迁移进来的底座

- `src/cJSON.c`
- `src/cJSON.h`
- `src/loginmanage.c`
- `src/loginmanage.h`
- `src/devicestatus.c`
- `src/devicestatus.h`
- `lib/libgo.a`
- `lib/libgo.so`

## 新增的维护系统骨架

- `src/main.c`
- `src/maintenance_api.c`
- `src/maintenance_api.h`
- `web/index.html`
- `web/config.js`
- `web/assets/maintain-app.js`
- `web/assets/maintain-app.css`
- `scripts/remote_upgrade.sh`
- `scripts/local_serial_upgrade.sh`
- `scripts/collect_logs.sh`
- `scripts/restart_service.sh`

## 当前定位

这个工程当前更像“边缘侧维护执行端”：

- 已保留本地 GoAhead 服务入口
- 已保留设备状态与系统日志接口
- 已新增维护系统四模块的前后端骨架
- 已增加节点状态落盘与心跳计数接口
- 已为远程升级和串口升级预留脚本入口

## 当前已落地的状态文件

- `data/node_state.json`
- `data/trace_records.json`

## 诊断结果导出依赖

- 当前病例诊断结果支持导出为 `Word(.docx)`、`TXT`、`JSON`
- 运行本地服务或部署到 RK3588 板子时，需要安装 `python3`
- 生成 Word 报告还需要安装 `python-docx`

```bash
python3 -m pip install python-docx
```

## PTH 脑肿瘤模型推理依赖

- 自动分割页当前使用项目内 `runtime/pytorch_models/t1ce/*.pth` 模型
- 模型推理不再依赖 RKNN / RKNNLite
- 部署环境需准备 PyTorch 运行依赖

```bash
python3 -m pip install torch numpy Pillow einops timm
```

## 后续建议

- 先完成节点注册、心跳和远程命令执行
- 再接入本地业务日志目录与批量上传
- 再补升级包校验、结果回执和回滚机制
- 最后补追溯记录落盘和审计查询
