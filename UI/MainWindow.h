#pragma once

#include <QMainWindow>

#include "Core/ActionPolicy.h"
#include "Core/Privilege.h"
#include "Core/Types.h"

class QAction;
class QLabel;
class QMenu;
class QPushButton;
class QStackedWidget;
class QTimer;

namespace Sn {

class NavBar;
class HomePage;
class ProcessPage;
class ResourcePage;
class SystemDebugPage;
class ExperimentalPage;
class NetworkPage;
class HookDriverPage;
class EditorPage;
class StabilityPage;
class MemoryEditorDialog;
class ProcessSampler;
class CrosshairPicker;
class ShadowDiffPage;
class InspectorPage;
class SnTracePage;
class NmfPage;
class SystemCheckPage;
class RulesPage;
class PersonalizePage;
class BackdropLayer;
class DimMask;
class QuickChips;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(bool startFullMode, QWidget* parent = nullptr);
    ~MainWindow() override;

    void activateFromOtherInstance();

protected:
    void closeEvent(QCloseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    enum class PickerMode { Process, Inspector };

    void buildUi();
    void buildNavActions();
    void buildMenu();
    void applyAppearance();
    // 个性化：主题色 / 背景 / 蒙板 / 顶栏自定义控件 -> 实际界面
    void applyPersonalization();
    void applyQuickChips();
    void layoutLayers();
    void handleQuickChip(const QString& id);
    void openPersonalizePage();
    void applyWindowPreset();
    void clampToScreen();
    void showEvent(QShowEvent* event) override;
    void applyOpacity(int percent);
    void refreshPrivilege();
    void updatePermissionChips();
    void updateModeChips();
    void updateMenuState();
    void handleElevateRequest();
    void handleEnableDebug();
    void handleToggleMode();
    void toggleFullMode(bool full);
    void autoLoadKernelComponent();
    void openSettings();
    void startCrosshair();
    void startInspectorCrosshair();
    void startPicker(PickerMode mode);
    void refreshPolicy();
    void updateStatusBar();
    void onSettingsChanged();

    ProcessSampler* m_sampler = nullptr;
    NavBar* m_navBar = nullptr;
    QStackedWidget* m_stack = nullptr;

    QLabel* m_permissionChip = nullptr;
    QLabel* m_modeChip = nullptr;
    QPushButton* m_menuButton = nullptr;
    QMenu* m_menu = nullptr;
    QAction* m_modeAction = nullptr;
    QAction* m_debugAction = nullptr;
    QAction* m_elevateAction = nullptr;
    QAction* m_darkAction = nullptr;
    QAction* m_opacityAction = nullptr;
    QLabel* m_statusPermission = nullptr;
    QLabel* m_statusSampling = nullptr;

    HomePage* m_homePage = nullptr;
    ResourcePage* m_resourcePage = nullptr;
    ProcessPage* m_processPage = nullptr;
    SystemDebugPage* m_systemDebugPage = nullptr;
    StabilityPage* m_experimentalPage = nullptr;
    NetworkPage* m_networkPage = nullptr;
    HookDriverPage* m_hookDriverPage = nullptr;
    EditorPage* m_editorPage = nullptr;
    ShadowDiffPage* m_shadowDiffPage = nullptr;
    InspectorPage* m_inspectorPage = nullptr;
    SnTracePage* m_snTracePage = nullptr;
    NmfPage* m_nmfPage = nullptr;
    SystemCheckPage* m_systemCheckPage = nullptr;
    RulesPage* m_rulesPage = nullptr;
    PersonalizePage* m_personalizePage = nullptr;

    BackdropLayer* m_backdrop = nullptr;
    DimMask* m_mask = nullptr;
    QuickChips* m_quickChips = nullptr;

    CrosshairPicker* m_picker = nullptr;
    PickerMode m_pickerMode = PickerMode::Process;

    QTimer* m_homeTimer = nullptr;
    PrivilegeStatus m_privilege;
    SystemSample m_lastSystem;
    int m_processCount = 0;
    bool m_readOnly = true;
};

} // namespace Sn
