#pragma once

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QStackedWidget;
class QTabBar;
class QTableWidget;

namespace Sn {

class HexEditorPage;

// 编辑器：一个入口 + 二级菜单（Hex / 文件查看 / 文件校验 / 文件数字签名 / 常规文本编辑器）
// 文件提权已移到“小工具 → 文件提权”。
class EditorPage : public QWidget
{
    Q_OBJECT

public:
    explicit EditorPage(QWidget* parent = nullptr);

private:
    void buildUi();
    QWidget* buildFileViewPanel();
    QWidget* buildVerifyPanel();
    QWidget* buildSignaturePanel();
    QWidget* buildTextEditorPanel();
    void browseInto(QLineEdit* edit, const QString& title, bool directory = false);
    void loadPreview();
    void runVerify();
    void inspectSignature();
    void openTextFile();
    void saveTextFile();

    QTabBar* m_menuBar = nullptr;
    QStackedWidget* m_stack = nullptr;
    HexEditorPage* m_hexPage = nullptr;

    // 文件查看
    QLineEdit* m_viewPath = nullptr;
    QLabel* m_viewInfo = nullptr;
    QPlainTextEdit* m_viewPreview = nullptr;

    // 文件校验
    QLineEdit* m_verifyPath = nullptr;
    QPlainTextEdit* m_verifyResult = nullptr;

    // 文件数字签名
    QLineEdit* m_signPath = nullptr;
    QTableWidget* m_signTable = nullptr;
    QLabel* m_signSummary = nullptr;

    // 常规文本编辑器
    QLineEdit* m_textPath = nullptr;
    QComboBox* m_textEncoding = nullptr;
    QPlainTextEdit* m_textEditor = nullptr;
    QLabel* m_textState = nullptr;
};

} // namespace Sn
