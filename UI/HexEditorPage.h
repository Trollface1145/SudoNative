#pragma once

#include <QByteArray>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;

namespace Sn {

class HexEditView;

// 十六进制编辑器：直接在视图上改字节（改动标黄），「保存并重载」写回原文件并回读校验
class HexEditorPage : public QWidget
{
    Q_OBJECT

public:
    explicit HexEditorPage(QWidget* parent = nullptr);

private:
    void buildUi();
    void openFile();
    void loadFile(const QString& path);
    void jumpToOffset();
    void findPattern();
    void saveAndReload();
    void updateStatus();

    QString m_path;
    QByteArray m_data;
    int m_highlightOffset = -1;

    QLabel* m_pathLabel = nullptr;
    QLabel* m_status = nullptr;
    QLineEdit* m_offsetEdit = nullptr;
    QLineEdit* m_searchEdit = nullptr;
    HexEditView* m_view = nullptr;
    QPushButton* m_saveButton = nullptr;
};

} // namespace Sn
