#include "UI/EditorPage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QTabBar>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QVector>

#include "Core/AuditLog.h"
#include "Core/SignatureCheck.h"
#include "Core/Types.h"
#include "UI/HexEditorPage.h"
#include "UI/Theme.h"

namespace Sn {

namespace {

QLabel* hintLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("HintText"));
    label->setWordWrap(true);
    return label;
}

void makeMono(QPlainTextEdit* edit)
{
    QFont font = edit->font();
    font.setFamily(QStringLiteral("Consolas"));
    edit->setFont(font);
}

} // namespace

EditorPage::EditorPage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    buildUi();
}

void EditorPage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(8);

    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("编辑器"), header);
    title->setObjectName(QStringLiteral("CardTitle"));
    headerLayout->addWidget(title);

    auto* chip = new QLabel(QStringLiteral("本地文件"), header);
    chip->setObjectName(QStringLiteral("ChipOk"));
    headerLayout->addWidget(chip);
    headerLayout->addStretch(1);
    root->addWidget(header);

    // 二级菜单
    m_menuBar = new QTabBar(this);
    m_menuBar->setObjectName(QStringLiteral("EditorMenu"));
    m_menuBar->setDrawBase(false);
    m_menuBar->setExpanding(false);
    m_menuBar->addTab(QStringLiteral("Hex"));
    m_menuBar->addTab(QStringLiteral("文件查看"));
    m_menuBar->addTab(QStringLiteral("文件校验"));
    m_menuBar->addTab(QStringLiteral("文件数字签名"));
    m_menuBar->addTab(QStringLiteral("常规文本编辑器"));
    root->addWidget(m_menuBar);

    m_stack = new QStackedWidget(this);
    m_hexPage = new HexEditorPage(m_stack);
    m_stack->addWidget(m_hexPage);
    m_stack->addWidget(buildFileViewPanel());
    m_stack->addWidget(buildVerifyPanel());
    m_stack->addWidget(buildSignaturePanel());
    m_stack->addWidget(buildTextEditorPanel());
    root->addWidget(m_stack, 1);

    connect(m_menuBar, &QTabBar::currentChanged, this, [this](int index) {
        if (index >= 0 && index < m_stack->count())
            m_stack->setCurrentIndex(index);
    });
    m_menuBar->setCurrentIndex(0);
}

void EditorPage::browseInto(QLineEdit* edit, const QString& title, bool directory)
{
    const QString path = directory
                             ? QFileDialog::getExistingDirectory(this, title, QString())
                             : QFileDialog::getOpenFileName(this, title, QString(), QStringLiteral("所有文件 (*.*)"));
    if (!path.isEmpty())
        edit->setText(path);
}

QWidget* EditorPage::buildFileViewPanel()
{
    auto* host = new QWidget(this);
    auto* layout = new QVBoxLayout(host);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setSpacing(8);

    auto* row = new QWidget(host);
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);

    m_viewPath = new QLineEdit(row);
    m_viewPath->setPlaceholderText(QStringLiteral("选择要查看的文件"));
    rowLayout->addWidget(m_viewPath, 1);

    auto* browse = new QPushButton(QStringLiteral("浏览…"), row);
    browse->setCursor(Qt::PointingHandCursor);
    rowLayout->addWidget(browse);

    auto* open = new QPushButton(QStringLiteral("查看"), row);
    open->setProperty("accent", true);
    open->setCursor(Qt::PointingHandCursor);
    rowLayout->addWidget(open);
    layout->addWidget(row);

    m_viewInfo = hintLabel(QStringLiteral("尚未选择文件。文本文件显示前 64 KB 内容，二进制文件显示前 512 字节的十六进制。"), host);
    layout->addWidget(m_viewInfo);

    m_viewPreview = new QPlainTextEdit(host);
    m_viewPreview->setReadOnly(true);
    m_viewPreview->setLineWrapMode(QPlainTextEdit::NoWrap);
    makeMono(m_viewPreview);
    layout->addWidget(m_viewPreview, 1);

    connect(browse, &QPushButton::clicked, this, [this]() { browseInto(m_viewPath, QStringLiteral("选择文件")); });
    connect(open, &QPushButton::clicked, this, &EditorPage::loadPreview);
    return host;
}

QWidget* EditorPage::buildVerifyPanel()
{
    auto* host = new QWidget(this);
    auto* layout = new QVBoxLayout(host);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setSpacing(8);

    auto* row = new QWidget(host);
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);

    m_verifyPath = new QLineEdit(row);
    m_verifyPath->setPlaceholderText(QStringLiteral("选择要校验的文件（哈希 + 数字签名）"));
    rowLayout->addWidget(m_verifyPath, 1);

    auto* browse = new QPushButton(QStringLiteral("浏览…"), row);
    browse->setCursor(Qt::PointingHandCursor);
    rowLayout->addWidget(browse);

    auto* run = new QPushButton(QStringLiteral("计算哈希并验签"), row);
    run->setProperty("accent", true);
    run->setCursor(Qt::PointingHandCursor);
    rowLayout->addWidget(run);
    layout->addWidget(row);

    layout->addWidget(hintLabel(QStringLiteral("哈希：BCrypt（SHA-256 / MD5）；数字签名：WinVerifyTrust + CryptQueryObject。"
                                               "校验只读文件，不修改任何内容。"),
                                host));

    m_verifyResult = new QPlainTextEdit(host);
    m_verifyResult->setReadOnly(true);
    makeMono(m_verifyResult);
    layout->addWidget(m_verifyResult, 1);

    connect(browse, &QPushButton::clicked, this, [this]() { browseInto(m_verifyPath, QStringLiteral("选择文件")); });
    connect(run, &QPushButton::clicked, this, &EditorPage::runVerify);
    return host;
}

QWidget* EditorPage::buildSignaturePanel()
{
    auto* host = new QWidget(this);
    auto* layout = new QVBoxLayout(host);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setSpacing(8);

    auto* row = new QWidget(host);
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);

    m_signPath = new QLineEdit(row);
    m_signPath->setPlaceholderText(QStringLiteral("选择要查看数字签名的文件（.exe / .dll / .sys / 脚本）"));
    rowLayout->addWidget(m_signPath, 1);

    auto* browse = new QPushButton(QStringLiteral("浏览…"), row);
    browse->setCursor(Qt::PointingHandCursor);
    rowLayout->addWidget(browse);

    auto* run = new QPushButton(QStringLiteral("读取签名信息"), row);
    run->setProperty("accent", true);
    run->setCursor(Qt::PointingHandCursor);
    rowLayout->addWidget(run);
    layout->addWidget(row);

    m_signSummary = hintLabel(QStringLiteral("把文件的 Authenticode 签名解出来：签名者、签发者、序列号、指纹、有效期、摘要算法。"), host);
    layout->addWidget(m_signSummary);

    m_signTable = new QTableWidget(host);
    m_signTable->setColumnCount(2);
    m_signTable->setHorizontalHeaderLabels({ QStringLiteral("字段"), QStringLiteral("值") });
    m_signTable->verticalHeader()->setVisible(false);
    m_signTable->setAlternatingRowColors(true);
    m_signTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_signTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    m_signTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_signTable->setColumnWidth(0, 160);
    layout->addWidget(m_signTable, 1);

    connect(browse, &QPushButton::clicked, this, [this]() { browseInto(m_signPath, QStringLiteral("选择文件")); });
    connect(run, &QPushButton::clicked, this, &EditorPage::inspectSignature);
    return host;
}

QWidget* EditorPage::buildTextEditorPanel()
{
    auto* host = new QWidget(this);
    auto* layout = new QVBoxLayout(host);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setSpacing(8);

    auto* row = new QWidget(host);
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);

    m_textPath = new QLineEdit(row);
    m_textPath->setPlaceholderText(QStringLiteral("打开一个文本文件，或直接在这里写，再另存"));
    rowLayout->addWidget(m_textPath, 1);

    auto* open = new QPushButton(QStringLiteral("打开…"), row);
    open->setCursor(Qt::PointingHandCursor);
    rowLayout->addWidget(open);

    m_textEncoding = new QComboBox(row);
    m_textEncoding->addItem(QStringLiteral("UTF-8"), QStringLiteral("utf8"));
    m_textEncoding->addItem(QStringLiteral("UTF-8 带 BOM"), QStringLiteral("utf8bom"));
    m_textEncoding->addItem(QStringLiteral("系统本地编码（GBK）"), QStringLiteral("local"));
    rowLayout->addWidget(m_textEncoding);

    auto* save = new QPushButton(QStringLiteral("保存"), row);
    save->setProperty("accent", true);
    save->setCursor(Qt::PointingHandCursor);
    rowLayout->addWidget(save);

    auto* saveAs = new QPushButton(QStringLiteral("另存为…"), row);
    saveAs->setCursor(Qt::PointingHandCursor);
    rowLayout->addWidget(saveAs);
    layout->addWidget(row);

    m_textState = hintLabel(QStringLiteral("可直接编辑并保存回原文件；保存会覆盖目标文件内容，操作会写入审计日志。"), host);
    layout->addWidget(m_textState);

    m_textEditor = new QPlainTextEdit(host);
    m_textEditor->setLineWrapMode(QPlainTextEdit::NoWrap);
    makeMono(m_textEditor);
    m_textEditor->setPlaceholderText(QStringLiteral("在这里输入文本…"));
    layout->addWidget(m_textEditor, 1);

    connect(open, &QPushButton::clicked, this, &EditorPage::openTextFile);
    connect(save, &QPushButton::clicked, this, &EditorPage::saveTextFile);
    connect(saveAs, &QPushButton::clicked, this, [this]() {
        const QString target = QFileDialog::getSaveFileName(this, QStringLiteral("另存为"), m_textPath->text(),
                                                           QStringLiteral("所有文件 (*.*)"));
        if (target.isEmpty())
            return;
        m_textPath->setText(target);
        saveTextFile();
    });
    return host;
}

void EditorPage::loadPreview()
{
    const QString path = m_viewPath->text().trimmed();
    const QFileInfo info(path);
    if (path.isEmpty() || !info.exists() || !info.isFile()) {
        m_viewInfo->setText(QStringLiteral("文件不存在：%1").arg(path));
        m_viewPreview->clear();
        return;
    }

    m_viewInfo->setText(QStringLiteral("大小 %1 · 创建 %2 · 修改 %3 · 只读 %4")
                            .arg(formatBytes(static_cast<quint64>(info.size())),
                                 info.birthTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                                 info.lastModified().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                                 info.isWritable() ? QStringLiteral("否") : QStringLiteral("是")));

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        m_viewInfo->setText(m_viewInfo->text() + QStringLiteral("\n打开失败：%1").arg(file.errorString()));
        m_viewPreview->clear();
        return;
    }

    const QByteArray head = file.read(64 * 1024);
    file.close();

    const bool binary = head.contains('\0');
    if (!binary) {
        m_viewPreview->setPlainText(QString::fromUtf8(head));
        return;
    }

    // 二进制：给出前 512 字节的十六进制 + ASCII
    const int limit = qMin(head.size(), 512);
    QString text;
    for (int offset = 0; offset < limit; offset += 16) {
        QString hex;
        QString ascii;
        for (int index = 0; index < 16; ++index) {
            if (offset + index < limit) {
                const unsigned char byte = static_cast<unsigned char>(head.at(offset + index));
                hex += QStringLiteral("%1 ").arg(byte, 2, 16, QLatin1Char('0'));
                ascii += (byte >= 0x20 && byte < 0x7F) ? QLatin1Char(static_cast<char>(byte)) : QLatin1Char('.');
            } else {
                hex += QStringLiteral("   ");
                ascii += QLatin1Char(' ');
            }
        }
        text += QStringLiteral("%1  %2  %3\n")
                    .arg(offset, 8, 16, QLatin1Char('0'))
                    .arg(hex.toUpper(), ascii);
    }
    m_viewPreview->setPlainText(text);
}

void EditorPage::runVerify()
{
    const QString path = m_verifyPath->text().trimmed();
    if (path.isEmpty()) {
        m_verifyResult->setPlainText(QStringLiteral("请先选择文件。"));
        return;
    }

    m_verifyResult->setPlainText(QStringLiteral("正在计算…"));
    const FileHashResult hash = hashFile(path);
    const SignatureResult signature = verifyFileSignature(path);

    QStringList lines;
    lines << QStringLiteral("文件：%1").arg(path);
    lines << QStringLiteral("大小：%1").arg(formatBytes(hash.sizeBytes));
    lines << QStringLiteral("");
    if (hash.ok) {
        lines << QStringLiteral("SHA-256：%1").arg(hash.sha256);
        lines << QStringLiteral("MD5：%1").arg(hash.md5);
    } else {
        lines << QStringLiteral("哈希计算失败：%1").arg(hash.error);
    }
    lines << QStringLiteral("");
    lines << QStringLiteral("数字签名：%1").arg(signature.detail);
    if (!signature.signer.isEmpty())
        lines << QStringLiteral("签名者：%1").arg(signature.signer);
    if (!signature.issuer.isEmpty())
        lines << QStringLiteral("签发者：%1").arg(signature.issuer);
    if (!signature.notAfter.isEmpty())
        lines << QStringLiteral("证书有效期：%1 ~ %2").arg(signature.notBefore, signature.notAfter);
    if (signature.checked)
        lines << QStringLiteral("WinVerifyTrust 返回：0x%1").arg(static_cast<quint32>(signature.status), 8, 16,
                                                                 QLatin1Char('0'));
    m_verifyResult->setPlainText(lines.join(QLatin1Char('\n')));
}

void EditorPage::inspectSignature()
{
    const QString path = m_signPath->text().trimmed();
    if (path.isEmpty()) {
        m_signSummary->setText(QStringLiteral("请先选择文件。"));
        m_signTable->setRowCount(0);
        return;
    }

    const SignatureResult result = verifyFileSignature(path);

    struct Row {
        QString field;
        QString value;
    };
    const QVector<Row> rows = {
        { QStringLiteral("文件"), path },
        { QStringLiteral("签名状态"), result.detail },
        { QStringLiteral("签名者"), result.signer },
        { QStringLiteral("签发者"), result.issuer },
        { QStringLiteral("摘要算法"), result.signatureAlgorithm },
        { QStringLiteral("证书序列号"), result.serial },
        { QStringLiteral("证书指纹 SHA-1"), result.thumbprint },
        { QStringLiteral("生效时间"), result.notBefore },
        { QStringLiteral("失效时间"), result.notAfter },
        { QStringLiteral("WinVerifyTrust"),
          result.checked ? QStringLiteral("0x%1").arg(static_cast<quint32>(result.status), 8, 16, QLatin1Char('0'))
                         : QStringLiteral("未执行") },
    };

    m_signTable->setRowCount(rows.size());
    for (int row = 0; row < rows.size(); ++row) {
        auto* name = new QTableWidgetItem(rows.at(row).field);
        name->setFlags(name->flags() & ~Qt::ItemIsEditable);
        m_signTable->setItem(row, 0, name);
        auto* value = new QTableWidgetItem(rows.at(row).value.isEmpty() ? QStringLiteral("—") : rows.at(row).value);
        value->setFlags(value->flags() & ~Qt::ItemIsEditable);
        m_signTable->setItem(row, 1, value);
    }

    m_signSummary->setText(result.hasSignature
                               ? QStringLiteral("%1：%2").arg(result.valid ? QStringLiteral("签名可信") :
                                                             QStringLiteral("签名存在但不被信任"),
                                                           result.detail)
                               : QStringLiteral("%1：文件没有 Authenticode 签名。").arg(path));
    AuditLog::instance().record(QStringLiteral("signature-inspect"), 0, path, result.checked, 0, result.detail);
}

void EditorPage::openTextFile()
{
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("打开文本文件"), m_textPath->text(),
                                                      QStringLiteral("文本文件 (*.txt *.ini *.md *.log *.json *.csv);;"
                                                                     "所有文件 (*.*)"));
    if (path.isEmpty())
        return;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        m_textState->setText(QStringLiteral("打开失败：%1").arg(file.errorString()));
        return;
    }
    const QByteArray data = file.readAll();
    file.close();

    // 先按 UTF-8 解，失败再退回本地编码（中文 Windows 上是 GBK）
    QByteArray payload = data;
    if (payload.startsWith("\xEF\xBB\xBF"))
        payload.remove(0, 3);
    QString text = QString::fromUtf8(payload);
    if (text.contains(QChar(0xFFFD)))
        text = QString::fromLocal8Bit(payload);

    m_textEditor->setPlainText(text);
    m_textPath->setText(path);
    m_textState->setText(QStringLiteral("已打开 %1（%2 字节）").arg(path).arg(data.size()));
}

void EditorPage::saveTextFile()
{
    const QString path = m_textPath->text().trimmed();
    if (path.isEmpty()) {
        m_textState->setText(QStringLiteral("请先指定保存路径（点“另存为…”）。"));
        return;
    }

    const QString encoding = m_textEncoding->currentData().toString();
    QByteArray payload;
    if (encoding == QStringLiteral("local"))
        payload = m_textEditor->toPlainText().toLocal8Bit();
    else {
        payload = m_textEditor->toPlainText().toUtf8();
        if (encoding == QStringLiteral("utf8bom"))
            payload.prepend("\xEF\xBB\xBF");
    }

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        m_textState->setText(QStringLiteral("保存失败：%1").arg(file.errorString()));
        return;
    }
    const qint64 written = file.write(payload);
    file.close();

    const bool ok = written == payload.size();
    m_textState->setText(ok ? QStringLiteral("已保存 %1（%2 字节，%3）")
                                  .arg(path)
                                  .arg(payload.size())
                                  .arg(m_textEncoding->currentText())
                            : QStringLiteral("写入不完整：%1 字节 / %2").arg(written).arg(payload.size()));
    AuditLog::instance().record(QStringLiteral("text-edit-save"), 0, path, ok, 0,
                                QStringLiteral("%1 字节 · %2").arg(payload.size()).arg(m_textEncoding->currentText()));
}

} // namespace Sn
