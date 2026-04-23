import json
import os
import sys

try:
    from docx import Document
    from docx.enum.text import WD_ALIGN_PARAGRAPH
    from docx.shared import Inches
except Exception as exc:
    print(
        f"缺少 python-docx，请先执行 python3 -m pip install python-docx。详细错误: {exc}",
        file=sys.stderr,
    )
    sys.exit(2)


def safe_text(value, fallback="-"):
    if value is None:
        return fallback
    text = str(value).strip()
    return text if text else fallback


def ensure_parent_dir(path):
    directory = os.path.dirname(path)
    if directory:
        os.makedirs(directory, exist_ok=True)


def add_key_value_table(document, rows):
    table = document.add_table(rows=0, cols=2)
    table.style = "Light List Accent 1"
    for key, value in rows:
        cells = table.add_row().cells
        cells[0].text = safe_text(key)
        cells[1].text = safe_text(value)
    return table


def add_image(cell, image_path, caption):
    paragraph = cell.paragraphs[0]
    paragraph.alignment = WD_ALIGN_PARAGRAPH.CENTER
    paragraph.add_run(safe_text(caption))
    if image_path and os.path.exists(image_path):
        try:
            cell.add_paragraph().add_run().add_picture(image_path, width=Inches(2.7))
        except Exception as exc:
            cell.add_paragraph(f"图片插入失败: {exc}")
    else:
        cell.add_paragraph("图片不存在")


def build_document(payload):
    document = Document()
    case_data = payload.get("case") or {}
    metrics = payload.get("metrics") or {}
    review = payload.get("review") or {}
    views = payload.get("views") or []
    summary_text = payload.get("summaryText") or payload.get("exportText") or ""

    title = document.add_heading("跨模态医学影像分割诊断报告", level=0)
    title.alignment = WD_ALIGN_PARAGRAPH.CENTER

    document.add_heading("基本信息", level=1)
    add_key_value_table(document, [
        ("caseId", case_data.get("caseId")),
        ("病例名称", case_data.get("caseName")),
        ("患者编号", case_data.get("patientId")),
        ("创建时间", case_data.get("createdAt")),
        ("导出时间", payload.get("generatedAt")),
    ])

    document.add_heading("量化指标", level=1)
    add_key_value_table(document, [
        ("增强区体积", metrics.get("enhancing_tumor_volume")),
        ("水肿区体积", metrics.get("edema_volume")),
        ("坏死核心体积", metrics.get("necrotic_core_volume")),
        ("总体积", metrics.get("total_tumor_volume")),
        ("最大径", metrics.get("max_diameter")),
        ("边界不规则度", metrics.get("boundary_irregularity")),
    ])

    document.add_heading("审核信息", level=1)
    add_key_value_table(document, [
        ("审核状态", review.get("status", "pending")),
        ("审核时间", review.get("time", "-")),
        ("审核备注", review.get("note", "")),
    ])

    document.add_heading("报告摘要", level=1)
    if summary_text.strip():
        for line in summary_text.splitlines():
            document.add_paragraph(line)
    else:
        document.add_paragraph("当前没有可用的报告摘要。")

    document.add_heading("图像结果", level=1)
    for view in views:
        document.add_heading(safe_text(view.get("label"), view.get("name")), level=2)
        table = document.add_table(rows=1, cols=2)
        table.style = "Table Grid"
        add_image(table.rows[0].cells[0], view.get("originPath"), f"原图: {safe_text(view.get('originFile'))}")
        add_image(table.rows[0].cells[1], view.get("maskPath"), f"分割结果: {safe_text(view.get('maskFile'))}")

    return document


def main():
    if len(sys.argv) != 3:
        print("Usage: python3 scripts/export_diagnosis_report.py <payload_json> <output_docx>", file=sys.stderr)
        sys.exit(1)

    payload_path = sys.argv[1]
    output_path = sys.argv[2]
    with open(payload_path, "r", encoding="utf-8") as handle:
        payload = json.load(handle)

    ensure_parent_dir(output_path)
    document = build_document(payload)
    document.save(output_path)
    print(f"Word report generated: {output_path}")


if __name__ == "__main__":
    main()
