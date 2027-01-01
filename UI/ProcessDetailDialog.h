#pragma once

#include <QDialog>

#include "Core/Types.h"

class QTabWidget;
class QTableWidget;
class QPlainTextEdit;
class QLabel;

namespace Sn {

class ProcessDetailDialog : public QDialog
{
    Q_OBJECT

public:
    explicit ProcessDetailDialog(const ProcessSample& sample, QWidget* parent = nullptr);

private:
    QWidget* buildOverviewPage();
    QWidget* buildModulePage();
    QWidget* buildTokenPage();
    QWidget* buildPebPage();
    void refreshModules();
    void unloadSelectedModule();
    void refreshToken();
    void refreshPeb();
    void toggleBeingDebugged();
    void openPebInMemoryEditor();
    QString buildPlainText() const;

    ProcessSample m_sample;
    QString m_protectionReason;
    bool m_critical = false;

    QTabWidget* m_tabs = nullptr;

    QTableWidget* m_modules = nullptr;
    QLabel* m_moduleSummary = nullptr;

    QPlainTextEdit* m_tokenText = nullptr;
    QTableWidget* m_privileges = nullptr;
    QLabel* m_tokenSummary = nullptr;

    QPlainTextEdit* m_pebText = nullptr;
    QLabel* m_pebSummary = nullptr;
    QString m_pebBaseText;
};

} // namespace Sn
