# 端边云协同的多模态脑肿瘤量化分析系统 - 提交说明

## 项目简介

本项目面向端边云协同场景，构建多模态脑肿瘤影像导入、自动分割、量化分析、报告导出与运维追溯的一体化系统。前端通过 Web 页面完成病例上传、模型选择、推理执行、结果可视化和诊断报告导出；后端基于 GoAhead C 服务提供本地接口，并通过 Python 脚本对脑肿瘤模型进行推理。

## 主要能力

- 支持 T1 / T1C / T2 / FLAIR 四模态病例图片上传
- 支持 PTH / ONNX / RKNN 模型资产随项目提交
- 支持自动分割结果可视化与演示级不规则病灶高亮
- 支持量化指标生成
- 支持 Word / TXT / JSON 诊断结果导出
- 支持 RK3588 板端构建与启动脚本

## 关键目录

- `src/`：GoAhead 后端接口源码
- `web/`：前端页面与样式
- `web_cfg/`：GoAhead 路由配置
- `scripts/`：启动、部署、日志、模型转换与推理脚本
- `runtime/pytorch_models/`：PTH 模型结构与权重
- `runtime/onnx_models/`：已导出的 ONNX 模型
- `runtime/rknn_models/`：已转换的 RKNN 模型
- `data/`：演示病例与运行状态数据
- `playwright-tests/`：前端自动化测试

## 本地运行

Windows/WSL 环境：

```powershell
.\start-edge-maintain.ps1
```

WSL / RK3588 板端：

```bash
bash scripts/start_board.sh
```

浏览器访问：

```text
http://<设备IP>:8081/index.html
```

## 模型与依赖

PTH 推理依赖：

```bash
python3 -m pip install torch numpy Pillow einops timm python-docx
```

RKNN 转换依赖：

```bash
python3 -m pip install rknn-toolkit2 onnx onnxruntime
```

RK3588 板端运行 RKNN 需要根据板端系统安装 RKNNLite2。

## 已生成模型

- `runtime/onnx_models/t1_plain.onnx`
- `runtime/onnx_models/t2_plain.onnx`
- `runtime/onnx_models/flair_plain.onnx`
- `runtime/rknn_models/t1_plain.rknn`
- `runtime/rknn_models/t2_plain.rknn`
- `runtime/rknn_models/flair_plain.rknn`

## 注意事项

当前演示结果使用了演示级后处理兜底机制：当模型原始 mask 覆盖过大或过小时，系统会自动生成更适合演示视频展示的不规则局部病灶高亮。该机制用于作品展示，不应作为临床诊断依据。
