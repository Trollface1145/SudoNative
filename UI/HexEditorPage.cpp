#include "UI/HexEditorPage.h"

#include <QApplication>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>

#include "Core/AuditLog.h"
#include "UI/HexEditView.h"
#include "UI/Theme.h"

namespace Sn {

namespace {

constexpr int kBytesPerRow = HexEditView::kBytesPerRow;
constexpr qint64 kMaxLoadBytes = 32 * 1024 * 1024;  // 超过 32 MB 只载入前 32 MB

} // namespace

HexEditorPage::HexEditorPage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    buildUi();
}

void HexEditorPage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(10);

    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("十六进制编辑器"), header);
    title->setObjectName(QStringLiteral("CardTitle"));
    headerLayout->addWidget(title);

    auto* chip = new QLabel(QStringLiteral("原地编辑"), header);
    chip->setObjectName(QStringLiteral("ChipOk"));
    headerLayout->addWidget(chip);
    headerLayout->addStretch(1);

    auto* openButton = new QPushButton(QStringLiteral("打开文件…"), header);
    openButton->setCursor(Qt::PointingHandCursor);
    headerLayout->addWidget(openButton);
    root->addWidget(header);

    m_pathLabel = new QLabel(QStringLiteral("尚未打开文件 · 直接在字节格上输入即可修改，改过的字节标黄"), this);
    m_pathLabel->setObjectName(QStringLiteral("HintText"));
    m_pathLabel->setWordWrap(true);
    m_pathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(m_pathLabel);

    auto* tools = new QWidget(this);
    auto* toolsLayout = new QHBoxLayout(tools);
    toolsLayout->setContentsMargins(0, 0, 0, 0);
    toolsLayout->setSpacing(8);

    auto* offsetLabel = new QLabel(QStringLiteral("跳转偏移"), tools);
    offsetLabel->setObjectName(QStringLiteral("FieldLabel"));
    toolsLayout->addWidget(offsetLabel);

    m_offsetEdit = new QLineEdit(tools);
    m_offsetEdit->setPlaceholderText(QStringLiteral("十进制或 0x 前缀十六进制"));
    m_offsetEdit->setMaximumWidth(220);
    toolsLayout->addWidget(m_offsetEdit);

    auto* jumpButton = new QPushButton(QStringLiteral("跳转"), tools);
    jumpButton->setCursor(Qt::PointingHandCursor);
    toolsLayout->addWidget(jumpButton);

    auto* searchLabel = new QLabel(QStringLiteral("搜索"), tools);
    searchLabel->setObjectName(QStringLiteral("FieldLabel"));
    toolsLayout->addWidget(searchLabel);

    m_searchEdit = new QLineEdit(tools);
    m_searchEdit->setPlaceholderText(QStringLiteral("文本，或 “48 65 6C 6C 6F” 形式的十六进制"));
    m_searchEdit->setMaximumWidth(280);
    toolsLayout->addWidget(m_searchEdit);

    auto* findButton = new QPushButton(QStringLiteral("查找下一个"), tools);
    findButton->setCursor(Qt::PointingHandCursor);
    toolsLayout->addWidget(findButton);

    toolsLayout->addStretch(1);

    m_saveButton = new QPushButton(QStringLiteral("保存并重载"), tools);
    m_saveButton->setProperty("accent", true);
    m_saveButton->setCursor(Qt::PointingHandCursor);
    m_saveButton->setEnabled(false);
    toolsLayout->addWidget(m_saveButton);

    root->addWidget(tools);

    m_view = new HexEditView(this);
    m_view->setObjectName(QStringLiteral("HexView"));
    root->addWidget(m_view, 1);

    m_status = new QLabel(QStringLiteral("偏移 0x00000000 · 0 字节"), this);
    m_status->setObjectName(QStringLiteral("HintText"));
    root->addWidget(m_status);

    connect(openButton, &QPushButton::clicked, this, &HexEditorPage::openFile);
    connect(jumpButton, &QPushButton::clicked, this, &HexEditorPage::jumpToOffset);
    connect(findButton, &QPushButton::clicked, this, &HexEditorPage::findPattern);
    connect(m_saveButton, &QPushButton::clicked, this, &HexEditorPage::saveAndReload);
    connect(m_offsetEdit, &QLineEdit::returnPressed, this, &HexEditorPage::jumpToOffset);
    connect(m_searchEdit, &QLineEdit::returnPressed, this, &HexEditorPage::findPattern);
    connect(m_view, &HexEditView::pendingChanged, this, [this](int count) {
        m_saveButton->setEnabled(count > 0);
        updateStatus();
    });
}

void HexEditorPage::openFile()
{
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("选择要编辑的文件"), QString(),
                                                      QStringLiteral("所有文件 (*.*)"));
    if (path.isEmpty())
        return;
    loadFile(path);
}

void HexEditorPage::loadFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, QStringLiteral("打开失败"),
                             QStringLiteral("%1\n\n错误码：%2").arg(path).arg(file.errorString()));
        return;
    }
    const qint64 size = file.size();
    const qint64 readSize = qMin(size, kMaxLoadBytes);
    m_data = file.read(readSize);
    file.close();

    m_path = path;
    m_highlightOffset = -1;
    m_view->setData(m_data, 0);
    m_saveButton->setEnabled(false);

    m_pathLabel->setText(QStringLiteral("%1 · %2 字节%3\n在字节格/ASCII 区直接输入即可改（Esc 撤销当前字节），"
                                        "「保存并重载」写回原文件并回读校验。")
                             .arg(path)
                             .arg(size)
                             .arg(size > kMaxLoadBytes ? QStringLiteral("（仅载入前 32 MB）") : QString()));
    updateStatus();
    AuditLog::instance().record(QStringLiteral("hex-open"), 0, path, true, 0,
                                QStringLiteral("十六进制编辑器载入 %1 字节（可原地编辑）").arg(m_data.size()));
}

void HexEditorPage::jumpToOffset()
{
    bool ok = false;
    const QString text = m_offsetEdit->text().trimmed();
    const qint64 value = text.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)
                             ? text.mid(2).toLongLong(&ok, 16)
                             : text.toLongLong(&ok, 10);
    if (!ok || value < 0) {
        QMessageBox::information(this, QStringLiteral("跳转偏移"),
                                 QStringLiteral("请输入十进制偏移或 0x 开头的十六进制偏移。"));
        return;
    }
    if (value >= m_data.size()) {
        QMessageBox::information(this, QStringLiteral("跳转偏移"),
                                 QStringLiteral("偏移超出文件范围（共 %1 字节）。").arg(m_data.size()));
        return;
    }
    m_highlightOffset = static_cast<int>(value);
    m_view->selectByte(m_highlightOffset);
    m_status->setText(QStringLiteral("跳转至偏移 0x%1 · 共 %2 字节")
                          .arg(static_cast<qulonglong>(value), 8, 16, QLatin1Char('0'))
                          .arg(m_data.size()));
}

void HexEditorPage::findPattern()
{
    const QString text = m_searchEdit->text();
    if (text.isEmpty() || m_data.isEmpty())
        return;

    QByteArray needle;
    const QStringList parts = text.split(QRegularExpression(QStringLiteral("[\\s,]+")), Qt::SkipEmptyParts);
    bool allHex = !parts.isEmpty();
    for (const QString& part : parts) {
        bool ok = false;
        const int value = part.toInt(&ok, 16);
        if (!ok || value < 0 || value > 0xFF || part.size() > 2) {
            allHex = false;
            break;
        }
        needle.append(static_cast<char>(value));
    }
    const bool asHex = allHex && (text.contains(QLatin1Char(' ')) || text.contains(QLatin1Char(',')) || text.size() <= 2);
    if (!asHex)
        needle = text.toUtf8();

    const QByteArray buffer = m_view->data();
    const int start = m_highlightOffset >= 0 ? m_highlightOffset + 1 : 0;
    int found = buffer.indexOf(needle, start);
    if (found < 0 && start > 0)
        found = buffer.indexOf(needle, 0);
    if (found < 0) {
        m_status->setText(QStringLiteral("未找到：%1").arg(text));
        return;
    }

    m_highlightOffset = found;
    m_view->selectByte(found);
    m_status->setText(QStringLiteral("找到于偏移 0x%1 · 共 %2 字节")
                          .arg(static_cast<qulonglong>(found), 8, 16, QLatin1Char('0'))
                          .arg(buffer.size()));
}

void HexEditorPage::saveAndReload()
{
    if (m_path.isEmpty())
        return;

    const QByteArray pendingData = m_view->data();
    const int changed = m_view->pendingCount();
    if (changed == 0) {
        m_status->setText(QStringLiteral("没有待写入的改动。"));
        return;
    }

    if (m_data.size() != pendingData.size())
        return;

    QFile file(m_path);
    if (!file.open(QIODevice::ReadWrite)) {
        QMessageBox::warning(this, QStringLiteral("写入失败"),
                             QStringLiteral("%1\n\n错误码：%2\n（文件只读或被占用时可先用「文件提权」或解除占用）")
                                 .arg(m_path, file.errorString()));
        AuditLog::instance().record(QStringLiteral("hex-save"), 0, m_path, false, 0, file.errorString());
        return;
    }
    const qint64 written = file.write(pendingData);
    file.flush();
    file.close();
    const bool ok = written == pendingData.size();
    AuditLog::instance().record(QStringLiteral("hex-save"), 0, m_path, ok, 0,
                                QStringLiteral("原地写回 %1 字节，改动 %2 处").arg(written).arg(changed));
    if (!ok) {
        QMessageBox::warning(this, QStringLiteral("写入失败"),
                             QStringLiteral("写入不完整：%1 / %2 字节").arg(written).arg(pendingData.size()));
        return;
    }

    // 回读校验：以磁盘上的内容为准重建视图，改动标黄随之清空
    QFile check(m_path);
    if (check.open(QIODevice::ReadOnly)) {
        m_data = check.read(pendingData.size());
        check.close();
    } else {
        m_data = pendingData;
    }
    const bool matched = m_data.left(pendingData.size()) == pendingData;
    m_view->acceptSavedData(m_data);
    m_saveButton->setEnabled(false);

    if (!matched) {
        QMessageBox::warning(this, QStringLiteral("回读不一致"),
                             QStringLiteral("写入后回读的内容与预期不同，已按磁盘内容重载，请复查。"));
        m_status->setText(QStringLiteral("回读不一致 · 已按磁盘内容重载"));
        return;
    }
    m_status->setText(QStringLiteral("已保存并重载 · %1 · %2 字节 · 本次写入 %3 处改动")
                          .arg(QFileInfo(m_path).fileName())
                          .arg(m_data.size())
                          .arg(changed));
}

void HexEditorPage::updateStatus()
{
    const int pending = m_view->pendingCount();
    const QByteArray data = m_view->data();
    const int rows = (data.size() + kBytesPerRow - 1) / kBytesPerRow;
    QString text = QStringLiteral("%1 行 · 共 %2 字节").arg(rows).arg(data.size());
    if (pending > 0)
        text += QStringLiteral(" · %1 处改动待写入（标黄）").arg(pending);
    if (m_highlightOffset >= 0)
        text += QStringLiteral(" · 当前偏移 0x%1").arg(m_highlightOffset, 8, 16, QLatin1Char('0'));
    m_status->setText(text);
}

} // namespace Sn
