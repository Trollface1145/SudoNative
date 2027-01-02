#include "UI/MainWindow.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFileInfo>
#include <QStringList>
#include <QMenu>
#include <QProcess>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

#include <windows.h>

#include "Core/AuditLog.h"
#include "Core/KernelLink.h"
#include "Core/Language.h"
#include "Core/Personalization.h"
#include "Core/ProcessSampler.h"
#include "Core/Settings.h"
#include "UI/BackdropLayer.h"
#include "UI/CrosshairPicker.h"
#include "UI/DangerDialogs.h"
#include "UI/Dialogs.h"
#include "UI/EditorPage.h"
#include "UI/GlassHelper.h"
#include "UI/HexEditorPage.h"
#include "UI/HomePage.h"
#include "UI/NavBar.h"
#include "UI/ProcessPage.h"
#include "UI/ReadOnlyPages.h"
#include "UI/InspectorPage.h"
#include "UI/NmfPage.h"
#include "UI/PersonalizePage.h"
#include "UI/QuickChips.h"
#include "UI/RulesPage.h"
#include "UI/SystemCheckPage.h"
#include "UI/ShadowDiffPage.h"
#include "UI/SnTracePage.h"
#include "UI/ResolutionDialog.h"
#include "UI/ResourcePage.h"
#include "UI/SettingsDialog.h"
#include "UI/Theme.h"
#include "UI/ToolsPages.h"

namespace Sn {

namespace {

// 启动阶段计时（SN_STARTUP_TRACE=1 时打到 stderr），只用来诊断启动慢在哪一段
QElapsedTimer g_stageClock;
bool g_stageTrace = false;

void traceStage(const char* what)
{
    if (g_stageTrace)
        fprintf(stderr, "[startup] %-22s %5lld ms\n", what,
                static_cast<long long>(g_stageClock.elapsed()));
}

// 全局样式表只在真的变了才设：qApp->setStyleSheet 会触发整棵控件树重新 polish，
// 16 个页面几千个控件一次就要好几秒。启动时 main() 已经按当前设置设过一次，
// 这里再原样设一遍纯属白花时间（实测两次重复设置占了启动的 8 秒）。
void applyGlobalStyleSheetIfChanged()
{
    const QString sheet =
        Theme::globalStyleSheet(AppSettings::opacityPercent(), AppSettings::scalePercent());
    if (qApp->styleSheet() == sheet)
        return;
    qApp->setStyleSheet(sheet);
}

// 一级导航（顺序即界面顺序）。分组入口的页面索引是该组首页，成员见 kNavGroups。
struct NavTopEntry
{
    const char* label;
    int page;
};

const NavTopEntry kNavTop[] = {
    { "主页", 0 },
    { "资源", 1 },
    { "进程", 2 },
    { "系统调试", 3 },
    { "编辑器", 4 },
    { "网络", 5 },
    { "内存Hook与驱动", 6 },
    { "小工具", 7 },
    { "稳定性", 8 },
    { "分析", 9 },
    { "体检", 13 },
};

// 一级栏放不下的页面挂到二级菜单里：分组首页 = 一级按钮，其余页面 = 二级入口。
struct NavGroupEntry
{
    int page;
    const char* group;
    const char* label;
};

const NavGroupEntry kNavGroups[] = {
    { 8, "稳定性", "压力源 / 变速箱" },
    { 12, "稳定性", "故障闭环" },
    { 9, "分析", "影子对比" },
    { 10, "分析", "应用检查器" },
    { 11, "分析", "时间线 / 回放" },
    { 13, "体检", "系统体检" },
    { 14, "体检", "只读规则" },
    // 个性化也挂在分组里：一级栏已经 11 个按钮，再塞第 12 个会把文字挤裁。
    // 分组首页（7）必须自己也作为成员登记，否则 mappedPages 会漏掉它。
    { 7, "小工具", "窗口 / 菜单 / 注册表" },
    { 15, "小工具", "个性化" },
};

} // namespace

MainWindow::MainWindow(bool startFullMode, QWidget* parent,
                       const std::function<void(const QString&, int)>& progress)
    : QMainWindow(parent)
    , m_progress(progress)
{
    setWindowTitle(QStringLiteral("SudoNative ") + QStringLiteral(SN_VERSION_STRING));

    // 界面语言跟随设置：命令行/测试里改了设置也能生效，不必每个入口自己调一遍
    Language::setCurrent(AppSettings::uiLanguage() == 1 ? Language::Ui::English
                                                       : Language::Ui::Chinese);

    const QRect available = screen() ? screen()->availableGeometry() : QRect(0, 0, 1280, 800);
    resize(qMin(1380, available.width() - 40), qMin(900, available.height() - 60));

    m_sampler = new ProcessSampler(this);
    reportProgress(QStringLiteral("采样器就绪"), 30);

    // 启动耗时诊断：设了 SN_STARTUP_TRACE 就把每个阶段打一行到 stderr，
    // 用来定位到底是哪个页面把启动拖到十几秒。
    g_stageTrace = qEnvironmentVariableIsSet("SN_STARTUP_TRACE");
    g_stageClock.restart();

    m_privilege = queryPrivilegeStatus();
    // 启动向导已经问过本次运行的模式：完全模式只在本次运行有效，不跨会话保持
    const bool wantFull = startFullMode && m_privilege.isElevated;
    m_readOnly = !wantFull;
    AppSettings::setFullMode(wantFull);
    AppSettings::setReadOnlyMode(m_readOnly);

    buildUi();
    traceStage("buildUi");
    reportProgress(QStringLiteral("页面构建完成"), 62);
    buildMenu();
    traceStage("buildMenu");

    const QByteArray geometry = AppSettings::windowGeometry();
    if (!geometry.isEmpty())
        restoreGeometry(geometry);
    applyWindowPreset();
    // 恢复的几何或预设可能大于当前屏幕（1280×768 等小屏），统一压回可用区域。
    // 注意：窗口边框不属于客户区，必须扣掉边框宽度，否则实测会比屏幕宽出十几像素。
    clampToScreen();
    traceStage("geometry");

    applyAppearance();
    traceStage("applyAppearance");
    applyPersonalization();
    traceStage("applyPersonalization");
    reportProgress(QStringLiteral("外观就绪"), 78);

    m_sampler->startSampling(AppSettings::refreshIntervalMs());
    traceStage("startSampling");

    m_homeTimer = new QTimer(this);
    m_homeTimer->setInterval(2000);
    connect(m_homeTimer, &QTimer::timeout, this, [this]() {
        // 首页不可见时不再每 2 秒重采一遍系统信息（注册表/卷/网卡都要走系统调用）
        if (m_stack && m_stack->currentIndex() != 0)
            return;
        m_homePage->refreshSystemInfo();
    });
    m_homeTimer->start();

    refreshPrivilege();
    m_processPage->setReadOnly(m_readOnly);
    m_processPage->applyInterval(AppSettings::refreshIntervalMs());
    m_resourcePage->setRefreshInterval(AppSettings::refreshIntervalMs());
    refreshPolicy();
    traceStage("refreshPolicy");

    if (wantFull)
        autoLoadKernelComponent();

    updateMenuState();
    updateStatusBar();

    // 语言切换：导航、菜单、顶栏、页面静态文案一起重套词典
    connect(Language::notifier(), &Language::LanguageNotifier::changed, this, &MainWindow::applyLanguage);
    applyLanguage();
    traceStage("applyLanguage");
    setPageActive(m_stack ? m_stack->currentIndex() : 0);
    traceStage("ctor end");
    reportProgress(QStringLiteral("窗口就绪"), 90);
}

MainWindow::~MainWindow()
{
    if (m_sampler)
        m_sampler->stopSampling();
}

void MainWindow::reportProgress(const QString& step, int percent)
{
    if (m_progress)
        m_progress(step, percent);
}

void MainWindow::setPageActive(int pageIndex)
{
    // 不可见的页面不刷新：首页的 1 秒概览与资源页的轮询只在当前页跑，
    // 否则切到别的页面后它们还在后台各自开线程/读性能计数器。
    m_homePage->setPageActive(pageIndex == 0);
    m_resourcePage->setPageActive(pageIndex == 1);
}

void MainWindow::applyLanguage()
{
    if (m_navBar)
        m_navBar->applyLanguage();

    // 顶栏状态与菜单里有一部分是运行时拼出来的文本，重建而不是靠遍历
    updatePermissionChips();
    updateModeChips();
    updateMenuState();

    Language::applyTo(this);

    if (m_processPage)
        m_processPage->applyLanguage();
    updateStatusBar();
}

void MainWindow::buildUi()
{
    auto* central = new QWidget(this);
    central->setObjectName(QStringLiteral("WindowRoot"));
    auto* root = new QVBoxLayout(central);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // 背景层先建、最后 lower()：永远垫在导航与页面底下，不吃鼠标
    m_backdrop = new BackdropLayer(central);
    m_backdrop->hide();

    m_navBar = new NavBar(central);
    for (const NavTopEntry& entry : kNavTop)
        m_navBar->addNavigationItem(entry.page, QString::fromUtf8(entry.label));
    for (const NavGroupEntry& entry : kNavGroups)
        m_navBar->addSubNavigationItem(QString::fromUtf8(entry.group), entry.page,
                                       QString::fromUtf8(entry.label));
    root->addWidget(m_navBar);

    buildNavActions();

    m_stack = new QStackedWidget(central);
    m_stack->setObjectName(QStringLiteral("PageStack"));

    m_homePage = new HomePage(m_stack);
    traceStage("page 0 Home");
    m_resourcePage = new ResourcePage(m_stack);
    traceStage("page 1 Resource");
    m_processPage = new ProcessPage(m_sampler, m_stack);
    traceStage("page 2 Process");
    m_systemDebugPage = new SystemDebugPage(m_stack);
    traceStage("page 3 SystemDebug");
    m_editorPage = new EditorPage(m_stack);
    traceStage("page 4 Editor");
    m_networkPage = new NetworkPage(m_stack);
    traceStage("page 5 Network");
    m_hookDriverPage = new HookDriverPage(m_stack);
    traceStage("page 6 HookDriver");
    m_experimentalPage = new StabilityPage(m_stack);
    traceStage("page 8 Stability");
    m_shadowDiffPage = new ShadowDiffPage(m_stack);
    traceStage("page 9 ShadowDiff");
    m_inspectorPage = new InspectorPage(m_stack);
    traceStage("page 10 Inspector");
    m_snTracePage = new SnTracePage(m_stack);
    traceStage("page 11 SnTrace");
    m_nmfPage = new NmfPage(m_stack);
    traceStage("page 12 Nmf");
    m_systemCheckPage = new SystemCheckPage(m_stack);
    traceStage("page 13 SystemCheck");
    m_rulesPage = new RulesPage(m_stack);
    traceStage("page 14 Rules");
    m_personalizePage = new PersonalizePage(m_stack);
    traceStage("page 15 Personalize");

    // 小工具：窗口管理 / 右键菜单管理 / 注册表管理
    auto* toolsHost = new QWidget(m_stack);
    auto* toolsLayout = new QVBoxLayout(toolsHost);
    toolsLayout->setContentsMargins(12, 10, 12, 10);
    toolsHost->setObjectName(QStringLiteral("PageRoot"));
    auto* toolsTabs = new QTabWidget(toolsHost);
    toolsTabs->setObjectName(QStringLiteral("ResourceTabs"));
    toolsTabs->setDocumentMode(true);
    toolsTabs->addTab(new WindowManagerPage(toolsTabs), QStringLiteral("窗口管理"));
    toolsTabs->addTab(new ShellMenuPage(toolsTabs), QStringLiteral("右键菜单管理"));
    toolsTabs->addTab(new RegistryPage(toolsTabs), QStringLiteral("注册表管理"));
    toolsTabs->addTab(new FilePrivilegePage(toolsTabs), QStringLiteral("文件提权"));
    toolsLayout->addWidget(toolsTabs);

    m_stack->addWidget(m_homePage);
    m_stack->addWidget(m_resourcePage);
    m_stack->addWidget(m_processPage);
    m_stack->addWidget(m_systemDebugPage);
    m_stack->addWidget(m_editorPage);
    m_stack->addWidget(m_networkPage);
    m_stack->addWidget(m_hookDriverPage);
    m_stack->addWidget(toolsHost);
    m_stack->addWidget(m_experimentalPage);
    m_stack->addWidget(m_shadowDiffPage);
    m_stack->addWidget(m_inspectorPage);
    m_stack->addWidget(m_snTracePage);
    m_stack->addWidget(m_nmfPage);
    m_stack->addWidget(m_systemCheckPage);
    m_stack->addWidget(m_rulesPage);
    m_stack->addWidget(m_personalizePage);

    root->addWidget(m_stack, 1);
    setCentralWidget(central);
    m_backdrop->lower();

    // 窗口蒙板：整窗最上层，WA_TransparentForMouseEvents 让点击全部穿透
    m_mask = new DimMask(this);
    m_mask->hide();

    // 状态栏
    auto* bar = statusBar();
    bar->setSizeGripEnabled(true);
    m_statusPermission = new QLabel(bar);
    m_statusPermission->setObjectName(QStringLiteral("HintText"));
    m_statusSampling = new QLabel(bar);
    m_statusSampling->setObjectName(QStringLiteral("HintText"));
    bar->addPermanentWidget(m_statusPermission);
    bar->addPermanentWidget(m_statusSampling);
    m_statusSampling->setText(QString());

    // 导航切换
    connect(m_navBar, &NavBar::navigationChanged, this, [this](int index) {
        m_stack->setCurrentIndex(index);
        setPageActive(index);
        if (index == 6)
            m_hookDriverPage->refreshKernelStatus();
        if (index == 9)
            m_shadowDiffPage->refreshKernelView();
    });

    connect(m_homePage, &HomePage::elevateRequested, this, &MainWindow::handleElevateRequest);

    connect(m_processPage, &ProcessPage::snapshotConsumed, this,
            [this](const SystemSample& system, int processCount) {
                m_lastSystem = system;
                m_processCount = processCount;
                if (!m_firstSnapshot) {
                    m_firstSnapshot = true;
                    reportProgress(QStringLiteral("首帧快照就绪"), 96);
                }
                m_homePage->refreshQuickStatus(system, processCount, m_sampler->interval(),
                                               m_processPage->isPaused());
                m_statusSampling->setText(QStringLiteral("进程 %1 · 整机 CPU %2%")
                                              .arg(processCount)
                                              .arg(system.cpuKnown ? QString::number(system.cpuPercent, 'f', 1)
                                                                   : QStringLiteral("—")));
            });

    connect(m_processPage, &ProcessPage::userMessage, this, [this](const QString& message) {
        statusBar()->showMessage(message, 6000);
    });

    connect(m_processPage, &ProcessPage::crosshairRequested, this, &MainWindow::startCrosshair);

    // 影子对比：双击差异行跳到进程表里选中该 PID（只跳转，不执行任何操作）
    connect(m_shadowDiffPage, &ShadowDiffPage::jumpToProcess, this, [this](quint32 pid) {
        m_stack->setCurrentIndex(2);
        m_navBar->setCurrentIndex(2);
        m_processPage->selectPid(pid);
    });
    connect(m_shadowDiffPage, &ShadowDiffPage::userMessage, this, [this](const QString& message) {
        statusBar()->showMessage(message, 6000);
    });

    // 应用检查器：只读卡片，三个跳转都只切页/选中，不执行任何危险操作
    connect(m_inspectorPage, &InspectorPage::jumpToProcess, this, [this](quint32 pid) {
        m_stack->setCurrentIndex(2);
        m_navBar->setCurrentIndex(2);
        m_processPage->selectPid(pid);
    });
    connect(m_inspectorPage, &InspectorPage::openProcessDetail, this, [this](quint32 pid) {
        m_stack->setCurrentIndex(2);
        m_navBar->setCurrentIndex(2);
        m_processPage->showProcessDetail(pid);
    });
    connect(m_inspectorPage, &InspectorPage::traceTarget, this, [this](quint32 pid) {
        m_stack->setCurrentIndex(11);
        m_navBar->setCurrentIndex(11);
        m_snTracePage->setTargetPid(pid);
    });
    connect(m_inspectorPage, &InspectorPage::pickRequested, this, &MainWindow::startInspectorCrosshair);
    connect(m_inspectorPage, &InspectorPage::userMessage, this, [this](const QString& message) {
        statusBar()->showMessage(message, 6000);
    });
    connect(m_snTracePage, &SnTracePage::userMessage, this, [this](const QString& message) {
        statusBar()->showMessage(message, 6000);
    });
    connect(m_nmfPage, &NmfPage::userMessage, this, [this](const QString& message) {
        statusBar()->showMessage(message, 6000);
    });
    connect(m_systemCheckPage, &SystemCheckPage::userMessage, this, [this](const QString& message) {
        statusBar()->showMessage(message, 6000);
    });
    connect(m_rulesPage, &RulesPage::userMessage, this, [this](const QString& message) {
        statusBar()->showMessage(message, 6000);
    });
    connect(m_processPage, &ProcessPage::inspectorRequested, this, [this](quint32 pid) {
        m_stack->setCurrentIndex(10);
        m_navBar->setCurrentIndex(10);
        m_inspectorPage->showPid(pid);
    });
    connect(m_processPage, &ProcessPage::traceRequested, this, [this](quint32 pid) {
        m_stack->setCurrentIndex(11);
        m_navBar->setCurrentIndex(11);
        m_snTracePage->setTargetPid(pid);
    });

    connect(m_personalizePage, &PersonalizePage::appearanceChanged, this,
            [this]() { applyPersonalization(); });
    connect(m_personalizePage, &PersonalizePage::quickChipsChanged, this,
            &MainWindow::applyQuickChips);
    connect(m_personalizePage, &PersonalizePage::userMessage, this, [this](const QString& message) {
        statusBar()->showMessage(message, 6000);
    });

    m_navBar->setCurrentIndex(0);
}

void MainWindow::buildNavActions()
{
    auto* right = m_navBar->rightArea();
    auto* rightLayout = qobject_cast<QHBoxLayout*>(right->layout());

    // 自定义控件：用户自己挑的快捷入口，排在最左边（状态 chip 与菜单固定在最右）
    m_quickChips = new QuickChips(right);
    rightLayout->addWidget(m_quickChips);
    rightLayout->setSpacing(6);   // 顶栏右侧收紧一点：小屏上差这几像素就顶破 1262
    connect(m_quickChips, &QuickChips::chipTriggered, this, &MainWindow::handleQuickChip);

    m_permissionChip = new QLabel(QStringLiteral("普通权限"), right);
    m_permissionChip->setObjectName(QStringLiteral("ChipWarn"));
    rightLayout->addWidget(m_permissionChip);

    m_modeChip = new QLabel(QStringLiteral("安全模式"), right);
    m_modeChip->setObjectName(QStringLiteral("ChipMuted"));
    rightLayout->addWidget(m_modeChip);

    // 顶部只留状态与一个菜单入口：设置、主题、透明度、切换模式都进二级菜单，避免与内容抢位置
    m_menuButton = new QPushButton(QStringLiteral("菜单"), right);
    m_menuButton->setCursor(Qt::PointingHandCursor);
    m_menuButton->setToolTip(QStringLiteral("设置 / 主题 / 模式 / 审计日志"));
    rightLayout->addWidget(m_menuButton);
}

void MainWindow::buildMenu()
{
    m_menu = new QMenu(this);

    m_modeAction = m_menu->addAction(QStringLiteral("进入完全模式"));
    connect(m_modeAction, &QAction::triggered, this, &MainWindow::handleToggleMode);

    m_debugAction = m_menu->addAction(QStringLiteral("启用 SeDebugPrivilege"));
    connect(m_debugAction, &QAction::triggered, this, &MainWindow::handleEnableDebug);

    m_elevateAction = m_menu->addAction(QStringLiteral("以管理员重启"));
    connect(m_elevateAction, &QAction::triggered, this, &MainWindow::handleElevateRequest);

    m_menu->addSeparator();

    QAction* settingsAction = m_menu->addAction(QStringLiteral("设置…"));
    connect(settingsAction, &QAction::triggered, this, &MainWindow::openSettings);

    m_darkAction = m_menu->addAction(QStringLiteral("暗色主题"));
    m_darkAction->setCheckable(true);
    connect(m_darkAction, &QAction::triggered, this, [this](bool checked) {
        AppSettings::setDarkMode(checked);
        applyAppearance();
        updateMenuState();
        updateStatusBar();
    });

    QMenu* opacityMenu = m_menu->addMenu(QStringLiteral("控件不透明度"));
    QActionGroup* opacityGroup = new QActionGroup(this);
    opacityGroup->setExclusive(true);
    for (int value : { 75, 85, 100 }) {
        QAction* action = opacityMenu->addAction(QStringLiteral("%1%").arg(value));
        action->setCheckable(true);
        action->setData(value);
        opacityGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, value]() {
            AppSettings::setOpacityPercent(value);
            applyOpacity(value);
            updateMenuState();
            updateStatusBar();
        });
    }

    m_menu->addSeparator();
    QAction* auditAction = m_menu->addAction(QStringLiteral("打开审计日志目录"));    connect(auditAction, &QAction::triggered, this, [this]() {
        const QString folder = QFileInfo(AuditLog::instance().filePath()).absolutePath();
        QProcess::startDetached(QStringLiteral("explorer.exe"), QStringList{ QDir::toNativeSeparators(folder) });
    });

    m_menu->addSeparator();
    QMenu* languageMenu = m_menu->addMenu(QStringLiteral("语言"));
    QActionGroup* languageGroup = new QActionGroup(this);
    languageGroup->setExclusive(true);
    const auto addLanguage = [this, languageMenu, languageGroup](const QString& label, int language) {
        QAction* action = languageMenu->addAction(label);
        action->setCheckable(true);
        action->setData(language);
        languageGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, language]() {
            Language::setCurrent(language == 1 ? Language::Ui::English : Language::Ui::Chinese);
            applyLanguage();
        });
    };
    addLanguage(QStringLiteral("中文"), 0);
    addLanguage(QStringLiteral("English"), 1);
    Language::applyTo(languageMenu);

    m_menu->addSeparator();
    QAction* personalizeAction = m_menu->addAction(QStringLiteral("个性化…"));
    connect(personalizeAction, &QAction::triggered, this, &MainWindow::openPersonalizePage);

    QAction* aboutAction = m_menu->addAction(QStringLiteral("关于 SudoNative"));
    connect(aboutAction, &QAction::triggered, this, [this]() {
        QMessageBox::about(this, QStringLiteral("关于 SudoNative"),
                           QStringLiteral("SudoNative %1\n\nWindows 原生调试 / 诊断工具箱。\n"
                                          "危险能力仅在完全模式下放开，每个动作都会二次确认并写入审计日志。")
                               .arg(QStringLiteral(SN_VERSION_STRING)));
    });

    m_menuButton->setMenu(m_menu);
}
void MainWindow::applyAppearance()
{
    Theme::setDarkMode(AppSettings::darkMode());
    applyGlobalStyleSheetIfChanged();
    applyOpacity(AppSettings::opacityPercent());
}

void MainWindow::applyPersonalization()
{
    const PersonalizeConfig config = Personalization::load();

    // 主题色：界面样式表、导航高亮、曲线都读 Theme，所以先定色再刷样式表
    if (config.accent.isCustom()) {
        Theme::setAccent(QColor(config.accent.start), QColor(config.accent.end));
    } else {
        Theme::setAccent(QColor(), QColor());
    }
    // 有背景图时页面底色透明，否则背景被 #F5F7FA 挡得严严实实
    Theme::setGlassPages(config.backdrop.enabled);
    Theme::setDarkMode(AppSettings::darkMode());
    applyGlobalStyleSheetIfChanged();

    m_backdrop->setConfig(config.backdrop);
    m_mask->setConfig(config.mask);
    applyQuickChips();

    m_homePage->applyAccentTheme();
    m_processPage->applyAccentTheme();
    m_resourcePage->applyAccentTheme();

    layoutLayers();
    update();
}

void MainWindow::applyQuickChips()
{
    const PersonalizeConfig config = Personalization::load();
    m_quickChips->setChips(config.quickChips);
}

void MainWindow::layoutLayers()
{
    if (m_backdrop) {
        QWidget* central = centralWidget();
        if (central) {
            m_backdrop->setGeometry(central->rect());
            m_backdrop->lower();
        }
    }
    if (m_mask) {
        m_mask->setGeometry(rect());
        if (m_mask->isVisible())
            m_mask->raise();
    }
}

void MainWindow::resizeEvent(QResizeEvent* event)
{
    QMainWindow::resizeEvent(event);
    layoutLayers();
}

void MainWindow::handleQuickChip(const QString& id)
{
    if (id == QStringLiteral("personalize")) {
        openPersonalizePage();
    } else if (id == QStringLiteral("crosshair")) {
        startCrosshair();
    } else if (id == QStringLiteral("shadowdiff")) {
        m_stack->setCurrentIndex(9);
        m_navBar->setCurrentIndex(9);
    } else if (id == QStringLiteral("inspector")) {
        m_stack->setCurrentIndex(10);
        m_navBar->setCurrentIndex(10);
    } else if (id == QStringLiteral("audit")) {
        const QString folder = QFileInfo(AuditLog::instance().filePath()).absolutePath();
        QProcess::startDetached(QStringLiteral("explorer.exe"),
                                QStringList{ QDir::toNativeSeparators(folder) });
    } else if (id == QStringLiteral("settings")) {
        openSettings();
    } else if (id == QStringLiteral("dark")) {
        AppSettings::setDarkMode(!AppSettings::darkMode());
        applyAppearance();
        updateMenuState();
        updateStatusBar();
    }
}

void MainWindow::openPersonalizePage()
{
    m_stack->setCurrentIndex(15);
    m_navBar->setCurrentIndex(15);
}

void MainWindow::applyOpacity(int percent)
{
    // V2：透明度只作用于控件（见 Theme::globalStyleSheet），整窗不再半透明
    Q_UNUSED(percent);
    applyGlobalStyleSheetIfChanged();
}

void MainWindow::applyWindowPreset()
{
    const int preset = AppSettings::windowPreset();
    switch (preset) {
    case 1:
        if (isMaximized())
            showNormal();
        resize(1280, 800);
        break;
    case 2:
        if (isMaximized())
            showNormal();
        resize(1440, 900);
        break;
    case 3:
        if (isMaximized())
            showNormal();
        resize(1600, 1000);
        break;
    case 4:
        showMaximized();
        break;
    default:
        break;
    }
    clampToScreen();
}

void MainWindow::showEvent(QShowEvent* event)
{
    QMainWindow::showEvent(event);
    // 原生边框只有显示后才确定宽度；再钳一次，避免整窗比屏幕宽出边框那十几像素
    QTimer::singleShot(0, this, &MainWindow::clampToScreen);
}

void MainWindow::clampToScreen()
{
    if (isMaximized())
        return;
    QScreen* current = screen();
    if (!current)
        return;
    const QRect avail = current->availableGeometry();
    const int borderW = qMax(0, frameGeometry().width() - width());
    const int borderH = qMax(0, frameGeometry().height() - height());
    // 再留 2px 余量，避免窗口贴边时被任务栏/边框吃掉像素
    const QSize target(qMin(size().width(), avail.width() - borderW - 2),
                       qMin(size().height(), avail.height() - borderH - 2));
    if (target != size())
        resize(target);
    QRect frame = frameGeometry();
    frame.moveTo(qBound(avail.left(), frame.left(), qMax(avail.left(), avail.right() - frame.width() + 1)),
                 qBound(avail.top(), frame.top(), qMax(avail.top(), avail.bottom() - frame.height() + 1)));
    move(frame.topLeft());
}

void MainWindow::openSettings()
{
    SettingsDialog dialog(m_privilege.isElevated, this);
    connect(&dialog, &SettingsDialog::settingsChanged, this, &MainWindow::onSettingsChanged);
    connect(&dialog, &SettingsDialog::resolutionChanged, this,
            [this](int scale, int preset, QSize size) {
                AppSettings::setScalePercent(scale);
                AppSettings::setWindowPreset(preset);
                applyAppearance();
                if (preset == 0) {
                    if (isMaximized())
                        showNormal();
                    resize(size);
                    clampToScreen();
                } else {
                    applyWindowPreset();
                }
                AppSettings::setWindowGeometry(saveGeometry());
            });
    dialog.exec();
}

void MainWindow::onSettingsChanged()
{
    applyAppearance();
    applyWindowPreset();

    m_sampler->setInterval(AppSettings::refreshIntervalMs());
    m_processPage->applyInterval(AppSettings::refreshIntervalMs());
    m_resourcePage->setRefreshInterval(AppSettings::refreshIntervalMs());

    m_readOnly = m_privilege.isElevated ? !AppSettings::fullMode() : false;
    m_processPage->setReadOnly(m_readOnly);
    m_homePage->refreshPrivilege(m_privilege, m_readOnly);
    updateMenuState();

    refreshPolicy();
    updateStatusBar();

    if (!m_readOnly && m_privilege.isElevated)
        autoLoadKernelComponent();
}

void MainWindow::refreshPrivilege()
{
    m_privilege = queryPrivilegeStatus();

    m_homePage->refreshPrivilege(m_privilege, m_readOnly);
    m_processPage->setPrivilege(m_privilege);
    updatePermissionChips();
    updateModeChips();
    updateStatusBar();
}

void MainWindow::updatePermissionChips()
{

    if (m_privilege.isElevated) {
        // 顶栏只放短状态，SeDebug 细节在工具提示与菜单里，省出横向空间给导航
        m_permissionChip->setText(m_privilege.debugPrivilegeEnabled
                                      ? Language::t(QStringLiteral("管理员 · SeDebug"))
                                      : Language::t(QStringLiteral("管理员")));
        m_permissionChip->setToolTip(m_privilege.debugPrivilegeEnabled
                                         ? Language::t(QStringLiteral("管理员权限 · SeDebugPrivilege 已启用"))
                                         : Language::t(QStringLiteral("管理员权限 · SeDebugPrivilege 未启用（菜单里可启用）")));
        m_permissionChip->setObjectName(m_privilege.debugPrivilegeEnabled ? QStringLiteral("ChipOk")
                                                                         : QStringLiteral("ChipWarn"));
    } else {
        m_permissionChip->setText(Language::t(QStringLiteral("普通权限")));
        m_permissionChip->setObjectName(QStringLiteral("ChipWarn"));
    }
    m_permissionChip->style()->unpolish(m_permissionChip);
    m_permissionChip->style()->polish(m_permissionChip);
}

void MainWindow::updateModeChips()
{
    if (!m_privilege.isElevated) {
        m_modeChip->setText(Language::t(QStringLiteral("安全模式（普通权限）")));
        m_modeChip->setObjectName(QStringLiteral("ChipWarn"));
    } else if (m_readOnly) {
        m_modeChip->setText(Language::t(QStringLiteral("安全模式")));
        m_modeChip->setObjectName(QStringLiteral("ChipMuted"));
    } else {
        m_modeChip->setText(Language::t(QStringLiteral("完全模式")));
        m_modeChip->setObjectName(QStringLiteral("ChipDanger"));
    }
    m_modeChip->setToolTip(m_readOnly ? QStringLiteral("只读：危险能力全部禁用")
                                      : QStringLiteral("完全模式：用户态危险能力已放开"));
    m_modeChip->style()->unpolish(m_modeChip);
    m_modeChip->style()->polish(m_modeChip);
}

void MainWindow::updateMenuState()
{
    if (!m_menu)
        return;

    m_modeAction->setText(m_readOnly ? Language::t(QStringLiteral("进入完全模式（本次运行）"))
                                     : Language::t(QStringLiteral("切换为安全模式")));
    m_modeAction->setEnabled(m_privilege.isElevated);

    const QString debugText = m_privilege.debugPrivilegeEnabled
                                  ? Language::t(QStringLiteral("SeDebugPrivilege：已启用"))
                                  : (m_privilege.debugPrivilegePresent
                                         ? Language::t(QStringLiteral("启用 SeDebugPrivilege（当前未启用）"))
                                         : Language::t(QStringLiteral("SeDebugPrivilege：令牌中不存在")));
    m_debugAction->setText(debugText);
    m_debugAction->setEnabled(!m_privilege.debugPrivilegeEnabled);

    m_elevateAction->setVisible(!m_privilege.isElevated);
    m_darkAction->setChecked(AppSettings::darkMode());

    // 勾选当前不透明度
    for (QAction* action : m_menu->findChildren<QAction*>()) {
        if (action->data().isValid() && action->data().toInt() > 0)
            action->setChecked(action->data().toInt() == AppSettings::opacityPercent());
    }

    m_menuButton->setToolTip(QStringLiteral("权限：%1 · 模式：%2 · 不透明度 %3%")
                                 .arg(m_privilege.isElevated ? QStringLiteral("管理员") : QStringLiteral("普通权限"),
                                      m_readOnly ? QStringLiteral("安全模式") : QStringLiteral("完全模式"),
                                      QString::number(AppSettings::opacityPercent())));
}
void MainWindow::handleElevateRequest()
{
    if (m_privilege.isElevated) {
        QMessageBox::information(this, QStringLiteral("以管理员重启"),
                                 QStringLiteral("当前已是管理员权限。"));
        return;
    }
    if (!Dialogs::confirmElevateRequest(this))
        return;

    QString error;
    if (!launchElevated(QStringLiteral("--elevated"), &error)) {
        AuditLog::instance().record(QStringLiteral("elevate-request"), GetCurrentProcessId(), QString(),
                                    false, 0, error);
        QMessageBox::warning(this, QStringLiteral("提权失败"), error);
        return;
    }

    AuditLog::instance().record(QStringLiteral("elevate-request"), GetCurrentProcessId(), QString(), true, 0,
                                QStringLiteral("已通过 ShellExecuteEx(runas) 启动管理员实例"));
    QApplication::quit();
}

void MainWindow::handleEnableDebug()
{
    if (!Dialogs::confirmEnableDebugPrivilege(this))
        return;

    QString error;
    const bool ok = enableDebugPrivilege(&error);
    AuditLog::instance().record(QStringLiteral("enable-sedebug"), GetCurrentProcessId(), QString(), ok, 0,
                                ok ? QStringLiteral("SeDebugPrivilege 已启用") : error);

    if (!ok) {
        QMessageBox::warning(this, QStringLiteral("启用 SeDebugPrivilege 失败"),
                             QStringLiteral("%1\n\n危险能力保持禁用：降低完整性级别需要 SeDebugPrivilege。").arg(error));
        refreshPrivilege();
        refreshPolicy();
        return;
    }

    refreshPrivilege();
    refreshPolicy();
    updateMenuState();
    statusBar()->showMessage(QStringLiteral("SeDebugPrivilege 已启用，已记入审计日志。"), 8000);
}

void MainWindow::handleToggleMode()
{
    if (!m_privilege.isElevated) {
        QMessageBox::information(this, QStringLiteral("启动模式"),
                                 QStringLiteral("完全模式需要管理员权限，请先“以管理员重启”。"));
        return;
    }
    const bool enableFull = m_readOnly;
    if (!DangerDialogs::confirmFullMode(this, enableFull))
        return;
    toggleFullMode(enableFull);
}

void MainWindow::toggleFullMode(bool full)
{
    AppSettings::setFullMode(full);
    AppSettings::setReadOnlyMode(!full);
    m_readOnly = !full;

    AuditLog::instance().record(QStringLiteral("mode-change"), GetCurrentProcessId(), QString(), true, 0,
                                full ? QStringLiteral("进入完全模式（用户态危险能力统一放开）")
                                     : QStringLiteral("切换为安全模式"));
    if (!full) {
        // 切回安全模式时同时收回危险能力开关，避免下次启动自动放开
        AppSettings::setAllowIntegrityChange(false);
        AppSettings::setAllowImageDelete(false);
        AppSettings::setAllowKernelComponent(false);
    } else {
        AppSettings::setAllowIntegrityChange(true);
        AppSettings::setAllowImageDelete(true);
        AppSettings::setAllowKernelComponent(true);
    }

    m_processPage->setReadOnly(m_readOnly);
    m_homePage->refreshPrivilege(m_privilege, m_readOnly);
    updateMenuState();
    updateModeChips();
    refreshPolicy();
    updateStatusBar();

    if (full) {
        autoLoadKernelComponent();
        statusBar()->showMessage(QStringLiteral("已进入完全模式：危险操作均需确认，PID 0/4 与系统关键进程仍为硬性拒绝。"),
                                 8000);
    } else {
        statusBar()->showMessage(QStringLiteral("已切换为安全模式：危险能力全部禁用。"), 8000);
    }
}

void MainWindow::autoLoadKernelComponent()
{
    if (m_readOnly || !m_privilege.isElevated)
        return;

    const KernelStatus status = queryKernelStatus();
    if (status.state == KernelComponentState::Running)
        return;
    if (!status.fileExists) {
        statusBar()->showMessage(QStringLiteral("完全模式：未找到 SudoNativeCore.sys，内核结束进程不可用。"), 8000);
        AuditLog::instance().record(QStringLiteral("kernel-enable"), GetCurrentProcessId(), QString(), false, 0,
                                    QStringLiteral("完全模式自动加载跳过：驱动文件缺失"));
        return;
    }

    const KernelAction action = enableKernelComponent();
    AuditLog::instance().record(QStringLiteral("kernel-enable"), GetCurrentProcessId(), QString(), action.ok,
                                action.win32Error,
                                QStringLiteral("完全模式自动加载：%1").arg(action.message));
    refreshPolicy();

    if (action.ok)
        statusBar()->showMessage(QStringLiteral("完全模式：内核组件已自动部署并启动。"), 8000);
    else
        statusBar()->showMessage(QStringLiteral("完全模式：内核组件自动加载失败（%1）。").arg(action.message),
                                 10000);
}

void MainWindow::startCrosshair()
{
    startPicker(PickerMode::Process);
}

void MainWindow::startInspectorCrosshair()
{
    startPicker(PickerMode::Inspector);
}

void MainWindow::startPicker(PickerMode mode)
{
    if (!m_picker) {
        m_picker = new CrosshairPicker(this);
        connect(m_picker, &CrosshairPicker::picked, this, [this](quint32 pid, const WindowTarget& target) {
            Q_UNUSED(pid);
            if (m_pickerMode == PickerMode::Inspector)
                m_inspectorPage->showPid(target.pid);
            else
                m_processPage->applyCrosshairTarget(target);
        });
        connect(m_picker, &CrosshairPicker::cancelled, this, [this]() {
            statusBar()->showMessage(QStringLiteral("已取消应用瞄准镜。"), 4000);
        });
    }
    m_pickerMode = mode;
    m_picker->start();
}

void MainWindow::refreshPolicy()
{
    ActionPolicy policy;
    policy.safeMode = m_readOnly;
    policy.allowTerminate = !m_readOnly;
    policy.allowCrosshair = true;

    if (m_readOnly)
        policy.terminateHint = QStringLiteral("安全模式：结束进程已禁用（横幅或设置中切换为完全模式）");
    else
        policy.terminateHint = QStringLiteral("需要目标进程的 PROCESS_TERMINATE 权限");

    const bool dangerBase = !m_readOnly && m_privilege.isElevated;
    QStringList unmet;
    if (m_readOnly)
        unmet << QStringLiteral("安全模式");
    else if (!m_privilege.isElevated)
        unmet << QStringLiteral("需要管理员权限");

    // V2.1：完全模式下用户态危险能力统一放开（不再逐项勾选），
    // 但 PID 0 / 4 / 受保护进程 / Windows 保护目录始终由下层硬性拒绝；
    // “删除自身映像”额外要求内核组件已加载（见 imageDeleteProtectionReason）。
    policy.allowIntegrityChange = dangerBase;
    if (policy.allowIntegrityChange)
        policy.integrityHint = m_privilege.debugPrivilegeEnabled
                                   ? QStringLiteral("只允许高完整性向低完整性降级")
                                   : QStringLiteral("只允许降级；未启用 SeDebugPrivilege 时高完整性目标会失败");
    else
        policy.integrityHint = unmet.join(QStringLiteral(" · "));

    policy.allowImageDelete = dangerBase;
    if (!policy.allowImageDelete)
        policy.imageHint = unmet.join(QStringLiteral(" · "));
    else
        policy.imageHint = QStringLiteral("删除前会二次确认；系统关键进程与 Windows 保护目录始终拒绝");

    const KernelStatus kernel = queryKernelStatus();
    const bool kernelGate = dangerBase;
    policy.fullMode = !m_readOnly;
    policy.allowKernelTerminate = kernelGate && kernel.state == KernelComponentState::Running
                                  && kernel.deviceOpen;
    if (policy.allowKernelTerminate)
        policy.kernelHint = QStringLiteral("通过已加载的 SudoNativeCore 驱动结束进程");
    else if (!kernelGate)
        policy.kernelHint = unmet.join(QStringLiteral(" · "));
    else if (!kernel.fileExists)
        policy.kernelHint = QStringLiteral("未找到 SudoNativeCore.sys（本机无 WDK 时无法编译）");
    else if (!kernel.serviceRunning)
        policy.kernelHint = QStringLiteral("内核服务未运行：完全模式下会自动尝试部署并启动");
    else
        policy.kernelHint = QStringLiteral("设备不可打开：请检查签名 / 测试签名 / HVCI 状态");

    m_processPage->setPolicy(policy);
    m_hookDriverPage->setKernelAllowed(kernelGate);
}

void MainWindow::updateStatusBar()
{
    const QString permission = m_privilege.isElevated
                                   ? QStringLiteral("权限：管理员 · 完整性 %1")
                                         .arg(integrityLevelText(m_privilege.integrity))
                                   : QStringLiteral("权限：普通权限（可查看基础进程信息）");

    m_statusPermission->setText(QStringLiteral("%1 · %2 · 控件不透明度 %3%")
                                    .arg(permission,
                                         m_readOnly ? QStringLiteral("安全模式")
                                                    : QStringLiteral("完全模式"),
                                         QString::number(AppSettings::opacityPercent())));
    m_statusPermission->setToolTip(QStringLiteral("审计日志：%1").arg(AuditLog::instance().filePath()));

    if (m_statusSampling->text().isEmpty())
        m_statusSampling->setText(QStringLiteral("等待首个采样…"));
}

void MainWindow::activateFromOtherInstance()
{
    if (isMinimized())
        showNormal();
    else
        show();
    raise();
    activateWindow();
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    AppSettings::setWindowGeometry(saveGeometry());
    if (m_sampler)
        m_sampler->stopSampling();
    QMainWindow::closeEvent(event);
}

} // namespace Sn









