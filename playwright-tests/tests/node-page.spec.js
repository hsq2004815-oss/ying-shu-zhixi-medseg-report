const fs = require('fs');
const path = require('path');
const { execFileSync } = require('child_process');
const { test, expect } = require('@playwright/test');

const CASE_STORE_PATH = path.resolve(__dirname, '../../data/cases.json');
const SAMPLE_CASE_ID = 'case-20260422100411';
const SAMPLE_CASE_INPUT_DIR = path.resolve(__dirname, `../../data/cases/${SAMPLE_CASE_ID}/input`);
const SAMPLE_CASE_OUTPUT_DIR = path.resolve(__dirname, `../../data/cases/${SAMPLE_CASE_ID}/output`);
const SAMPLE_SOURCE_DIR = path.resolve(__dirname, '../../runtime/medseg_test');

function copyFixtureImage(sourceName, targetName) {
  fs.copyFileSync(path.join(SAMPLE_SOURCE_DIR, sourceName), path.join(SAMPLE_CASE_INPUT_DIR, targetName));
}

function ensureSampleCase() {
  fs.mkdirSync(SAMPLE_CASE_INPUT_DIR, { recursive: true });
  fs.mkdirSync(SAMPLE_CASE_OUTPUT_DIR, { recursive: true });

  copyFixtureImage('t1.png', 'T1.png');
  copyFixtureImage('t1c.png', 'T1C.png');
  copyFixtureImage('t2.png', 'T2.png');
  copyFixtureImage('flair.png', 'FLAIR.png');
  fs.copyFileSync(path.join(SAMPLE_CASE_INPUT_DIR, 'T1.png'), path.join(SAMPLE_CASE_OUTPUT_DIR, 'axial_mask.png'));
  fs.copyFileSync(path.join(SAMPLE_CASE_INPUT_DIR, 'T1C.png'), path.join(SAMPLE_CASE_OUTPUT_DIR, 'coronal_mask.png'));
  fs.copyFileSync(path.join(SAMPLE_CASE_INPUT_DIR, 'T2.png'), path.join(SAMPLE_CASE_OUTPUT_DIR, 'sagittal_mask.png'));

  const modalities = {
    T1: { fileName: 'T1.png', clientFilename: 'T1.png', path: `data/cases/${SAMPLE_CASE_ID}/input/T1.png`, status: 'ready', width: 1, height: 1 },
    T1C: { fileName: 'T1C.png', clientFilename: 'T1C.png', path: `data/cases/${SAMPLE_CASE_ID}/input/T1C.png`, status: 'ready', width: 1, height: 1 },
    T2: { fileName: 'T2.png', clientFilename: 'T2.png', path: `data/cases/${SAMPLE_CASE_ID}/input/T2.png`, status: 'ready', width: 1, height: 1 },
    FLAIR: { fileName: 'FLAIR.png', clientFilename: 'FLAIR.png', path: `data/cases/${SAMPLE_CASE_ID}/input/FLAIR.png`, status: 'ready', width: 1, height: 1 }
  };
  const meta = {
    caseId: SAMPLE_CASE_ID,
    caseName: '测试',
    patientId: '1212',
    createdAt: '2026-04-22 10:04:11',
    inputDir: `data/cases/${SAMPLE_CASE_ID}/input`,
    outputDir: `data/cases/${SAMPLE_CASE_ID}/output`,
    modalities,
    preprocessStatus: 'ready',
    inferenceStatus: 'completed',
    resultStatus: 'ready',
    reviewStatus: 'pending'
  };
  fs.writeFileSync(
    path.resolve(SAMPLE_CASE_INPUT_DIR, '../meta.json'),
    `${JSON.stringify(meta, null, '\t')}\n`,
    'utf8'
  );
  fs.writeFileSync(
    path.join(SAMPLE_CASE_OUTPUT_DIR, 'metrics.json'),
    `${JSON.stringify({
      enhancing_tumor_volume: 1,
      edema_volume: 2,
      necrotic_core_volume: 3,
      total_tumor_volume: 6,
      max_diameter: 4.5,
      boundary_irregularity: 0.12
    }, null, '\t')}\n`,
    'utf8'
  );

  let store = { cases: [], currentCaseId: '' };
  if (fs.existsSync(CASE_STORE_PATH)) {
    try {
      store = JSON.parse(fs.readFileSync(CASE_STORE_PATH, 'utf8'));
    } catch (error) {
      store = { cases: [], currentCaseId: '' };
    }
  }
  store.cases = (store.cases || []).filter((item) => item.caseId !== SAMPLE_CASE_ID);
  store.cases.push({
    caseId: SAMPLE_CASE_ID,
    caseName: '测试',
    patientId: '1212',
    createdAt: '2026-04-22 10:04:11',
    uploadStatus: 'completed',
    preprocessStatus: 'ready',
    inferenceStatus: 'completed',
    resultStatus: 'ready',
    reviewStatus: 'pending',
    modalitiesReady: 4,
    caseDir: `data/cases/${SAMPLE_CASE_ID}`
  });
  store.currentCaseId = SAMPLE_CASE_ID;
  fs.writeFileSync(CASE_STORE_PATH, `${JSON.stringify(store, null, '\t')}\n`, 'utf8');
}

test.beforeEach(() => {
  ensureSampleCase();
});

function useCurrentCase(caseId) {
  const originalText = fs.readFileSync(CASE_STORE_PATH, 'utf8');
  const store = JSON.parse(originalText);
  store.currentCaseId = caseId;
  fs.writeFileSync(CASE_STORE_PATH, `${JSON.stringify(store, null, '\t')}\n`, 'utf8');
  return () => {
    fs.writeFileSync(CASE_STORE_PATH, originalText, 'utf8');
  };
}

test('overview shows medseg product homepage', async ({ page }) => {
  await page.goto('/index.html#/overview');

  await expect(page).toHaveTitle(/端边云协同的多模态脑肿瘤量化分析系统/);
  await expect(page.locator('h1').first()).toHaveText('端边云协同的多模态脑肿瘤量化分析系统');
  await expect(page.getByRole('button', { name: '开始病例导入' })).toBeVisible();
  await expect(page.getByText('核心功能流程')).toBeVisible();
});

test('node page shows case upload workflow', async ({ page }) => {
  await page.goto('/index.html#/node');

  await expect(page.getByRole('heading', { name: '影像导入与预处理' })).toBeVisible();
  await expect(page.getByRole('button', { name: '上传四模态病例' })).toBeVisible();
  await expect(page.getByText('当前病例模态')).toBeVisible();
  await expect(page.getByRole('heading', { name: '病例索引' })).toBeVisible();
});

test('node page keeps four modality previews before upload', async ({ page }) => {
  await page.goto('/index.html#/node');

  await page.locator('[data-case-field="caseName"]').fill('BraTS_preview_case');
  await page.locator('[data-case-file-input="t1"]').setInputFiles(path.join(SAMPLE_CASE_INPUT_DIR, 'T1.png'));
  await page.locator('[data-case-file-input="t1c"]').setInputFiles(path.join(SAMPLE_CASE_INPUT_DIR, 'T1C.png'));
  await page.locator('[data-case-file-input="t2"]').setInputFiles(path.join(SAMPLE_CASE_INPUT_DIR, 'T2.png'));
  await page.locator('[data-case-file-input="flair"]').setInputFiles(path.join(SAMPLE_CASE_INPUT_DIR, 'FLAIR.png'));

  await expect(page.locator('.case-upload-image')).toHaveCount(4);
  await expect(page.locator('.case-upload-summary .value').first()).toHaveText('4 / 4');
  await expect(page.getByRole('button', { name: '上传四模态病例' })).toBeEnabled();
});

test('node page can clear current case and fall back to the latest remaining case', async ({ page }) => {
  const currentCaseCard = page.locator('.workspace-card').filter({ has: page.getByText('当前病例摘要') });
  const caseNameValue = currentCaseCard.locator('.detail-list strong').nth(1);
  const tempCaseName = `PW_delete_case_${Date.now()}`;

  await page.goto('/index.html#/node');
  const initialCaseName = (await caseNameValue.textContent()).trim();
  expect(initialCaseName).toBeTruthy();
  await expect(page.getByRole('button', { name: '清除当前病例' })).toBeVisible();

  await page.locator('[data-case-field="caseName"]').fill(tempCaseName);
  await page.locator('[data-case-file-input="t1"]').setInputFiles(path.join(SAMPLE_CASE_INPUT_DIR, 'T1.png'));
  await page.locator('[data-case-file-input="t1c"]').setInputFiles(path.join(SAMPLE_CASE_INPUT_DIR, 'T1C.png'));
  await page.locator('[data-case-file-input="t2"]').setInputFiles(path.join(SAMPLE_CASE_INPUT_DIR, 'T2.png'));
  await page.locator('[data-case-file-input="flair"]').setInputFiles(path.join(SAMPLE_CASE_INPUT_DIR, 'FLAIR.png'));
  await page.getByRole('button', { name: '上传四模态病例' }).click();

  await expect(page.getByText('病例已上传，4 个模态均已就绪。')).toBeVisible({ timeout: 20_000 });
  await expect(caseNameValue).toHaveText(tempCaseName);

  page.once('dialog', (dialog) => dialog.accept());
  await page.getByRole('button', { name: '清除当前病例' }).click();

  await expect(caseNameValue).toHaveText(initialCaseName);
  await expect(page.getByText(tempCaseName)).toHaveCount(0);
});

test('upgrade page shows inference configuration', async ({ page }) => {
  await page.goto('/index.html#/upgrade');

  await expect(page.getByRole('heading', { name: '自动分割与推理执行' })).toBeVisible();
  await expect(page.locator('.form-field span').filter({ hasText: '选择对应模态' })).toBeVisible();
  await expect(page.locator('[data-runtime-field="selectedImageModel"] option')).toContainText([
    '请选择对应模态',
    'FLAIR',
    'T1',
    'T2'
  ]);
  await expect(page.getByRole('button', { name: '刷新模型列表' })).toBeVisible();
  await expect(page.getByRole('button', { name: '保存推理配置' })).toBeVisible();
});

test('runtime config exposes pytorch pth models', async ({ request }) => {
  const response = await request.get('/action/runtimeConfig');
  expect(response.ok()).toBeTruthy();
  const payload = await response.json();
  const models = payload.datas.availableImageModels;
  expect(models).toEqual(expect.arrayContaining(['t1ce/t1.pth', 't1ce/t2.pth', 't1ce/flair.pth']));
  expect(models.some((item) => item.endsWith('.rknn'))).toBeFalsy();
  expect(payload.datas.config.processorScript).toBe('scripts/model_processors/pth_brain_tumor_infer.py');
  expect(payload.datas.config.imageModelDir).toBe('runtime/pytorch_models');
});

test('logs and trace pages expose visualization and report workflow', async ({ page }) => {
  await page.goto('/index.html#/logs');
  await expect(page.getByRole('heading', { name: '多维结果可视化' })).toBeVisible();
  await expect(page.getByRole('heading', { name: '三维重建界面' })).toBeVisible();
  await expect(page.locator('[data-recon3d-volume]')).toBeVisible();

  await page.goto('/index.html#/trace');
  await expect(page.getByRole('heading', { name: '量化分析与报告生成' })).toBeVisible();
  await expect(page.getByRole('button', { name: '保存审核记录' })).toBeVisible();
  await expect(page.getByRole('button', { name: '导出 Word' })).toBeVisible();
  await expect(page.getByRole('button', { name: '导出 TXT' })).toBeVisible();
  await expect(page.getByRole('button', { name: '导出 JSON' })).toBeVisible();
});

test('trace page can download json and txt reports', async ({ page }, testInfo) => {
  const restoreCurrentCase = useCurrentCase(SAMPLE_CASE_ID);
  try {
    await page.goto('/index.html#/trace');

    const [jsonDownload] = await Promise.all([
      page.waitForEvent('download'),
      page.getByRole('button', { name: '导出 JSON' }).click()
    ]);
    const jsonPath = testInfo.outputPath(jsonDownload.suggestedFilename());
    await jsonDownload.saveAs(jsonPath);
    const jsonData = JSON.parse(fs.readFileSync(jsonPath, 'utf8'));
    expect(jsonData.case.caseId).toBe(SAMPLE_CASE_ID);
    expect(jsonData.summaryText).toContain('增强区体积');
    expect(jsonData.views.length).toBeGreaterThanOrEqual(1);
    expect(jsonData.views[0].status).toBe('ready');

    const [txtDownload] = await Promise.all([
      page.waitForEvent('download'),
      page.getByRole('button', { name: '导出 TXT' }).click()
    ]);
    const txtPath = testInfo.outputPath(txtDownload.suggestedFilename());
    await txtDownload.saveAs(txtPath);
    const txtContent = fs.readFileSync(txtPath, 'utf8');
    expect(txtContent).toContain('跨模态医学影像分割诊断报告');
    expect(txtContent).toContain('[量化指标]');
    expect(txtContent).toContain('[图像结果]');
  } finally {
    restoreCurrentCase();
  }
});

test('report export endpoint can generate docx report', async ({ request }, testInfo) => {
  const restoreCurrentCase = useCurrentCase(SAMPLE_CASE_ID);
  try {
    const response = await request.get('/action/reportExport?format=docx');
    expect(response.ok()).toBeTruthy();
    expect(response.headers()['content-type']).toContain('application/vnd.openxmlformats-officedocument.wordprocessingml.document');
    expect(response.headers()['content-disposition']).toContain('attachment; filename=');

    const docxPath = testInfo.outputPath('diagnosis-report.docx');
    fs.writeFileSync(docxPath, Buffer.from(await response.body()));

    execFileSync('python', [
      '-c',
      [
        'import sys, zipfile',
        'docx_path = sys.argv[1]',
        'with zipfile.ZipFile(docx_path) as archive:',
        '    names = archive.namelist()',
        "    assert 'word/document.xml' in names",
      "    document_xml = archive.read('word/document.xml').decode('utf-8')",
      "    assert '跨模态医学影像分割诊断报告' in document_xml",
      "    media_files = [name for name in names if name.startswith('word/media/')]",
      '    assert len(media_files) >= 1',
      "print('docx-ok')"
      ].join('\n'),
      docxPath
    ], { stdio: 'pipe' });
  } finally {
    restoreCurrentCase();
  }
});
