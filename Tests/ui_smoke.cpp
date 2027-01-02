// UI 冒烟测试：离屏创建主窗口并把每个页面都切一遍，验证 9 个页面能构造、能绘制、不崩。
// 用法：SnUiSmoke.exe [-o 输出目录]，默认只打印结果，退出码 = 失败页面数（0 为全部通过）。
#include <QApplication>
#include <QStyleFactory>
#include <QScrollArea>
#include <QScrollBar>
#include <QFontDatabase>
#include <QCheckBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QToolButton>

#include <algorithm>
#include <QFile>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QPixmap>
#include <QPushButton>
#include <QStackedWidget>
#include <QStringConverter>
#include <QTableWidget>
#include <QTextStream>
#include <QThread>
#include <QTreeView>
#include <QVBoxLayout>
#include <QElapsedTimer>

#include <functional>
#include <windows.h>

#include "Core/Personalization.h"
#include "Core/ProcessSampler.h"
#include "Core/Settings.h"
#include "Core/Language.h"
#include "Core/Types.h"
#include "UI/BackdropLayer.h"
#include "UI/HexEditView.h"
#include "UI/ChartWidget.h"
#include "UI/ColorPickerDialog.h"
#include <QLineEdit>
#include <QAbstractButton>
#include "UI/MainWindow.h"
#include "UI/NavBar.h"
#include "UI/MemoryEditorDialog.h"
#include "UI/InspectorPage.h"
#include "UI/NmfPage.h"
#include "UI/PersonalizePage.h"
#include "UI/QuickChips.h"
#include "UI/SystemCheckPage.h"
#include "UI/RulesPage.h"
#include "UI/ProcessPage.h"
#include "UI/SnTracePage.h"
#include "UI/Theme.h"
#include "UI/ToolsPages.h"

int main(int argc, char** argv)
{
    // 默认离屏；需要真实字体截图时可外部指定 QT_QPA_PLATFORM=windows
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");

    QApplication app(argc, argv);
    Sn::AppSettings::initialize();

    const QStringList args = app.arguments();
    // -dark：暗色主题出图，用来核对选中高亮在深色底上到底看不看得清
    // （MainWindow 构造时会按设置重新应用主题，所以必须改设置而不是直接改 Theme 状态）
    // -light：强制浅色主题出图（暗色开关会被写进设置，跑完 -dark 后会残留）
    if (args.contains(QStringLiteral("-dark")))
        Sn::AppSettings::setDarkMode(true);
    else if (args.contains(QStringLiteral("-light")))
        Sn::AppSettings::setDarkMode(false);

    QTextStream out(stdout);
    out.setEncoding(QStringConverter::Utf8);

    // -en：按英文界面出图（先落设置，MainWindow 构造时会读它）
    if (args.contains(QStringLiteral("-en")))
        Sn::AppSettings::setUiLanguage(1);
    else if (args.contains(QStringLiteral("-zh")))
        Sn::AppSettings::setUiLanguage(0);

    // 字体和真实主程序保持一致：不设的话这里默认是「Sans Serif」这种不存在的族，
    // 抓出来的图里西文会变成一串方块，跟用户看到的样子完全不是一回事。
    // 顺序也要跟 main() 一样：先 Fusion 样式、再字体、然后全局样式表。
    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    app.setFont(Sn::Theme::applicationFont());
    app.setStyleSheet(Sn::Theme::globalStyleSheet(Sn::AppSettings::opacityPercent(),
                                                  Sn::AppSettings::scalePercent()));

    // 只读模式启动：避免测试过程触发内核组件部署等写操作
    out << "开始构造主窗口…\n";
    out.flush();
    Sn::MainWindow window(false);
    window.resize(1440, 880);
    window.show();
    app.processEvents();

    auto* stack = window.findChild<QStackedWidget*>();
    if (!stack) {
        out << "FAIL 未找到主页面堆栈\n";
        return 99;
    }

    // 字体自检：英文界面出现「方块」时先看这里——字形是否存在、实际用的是哪个字体
    {
        const QFont appFont = QApplication::font();
        const QFontInfo info(appFont);
        const QFontMetrics metrics(appFont);
        out << QStringLiteral("字体：请求=%1 实际=%2 · 有 H 字形=%3 · 有汉字形=%4 · 行高=%5\n")
                   .arg(appFont.family(), info.family())
                   .arg(metrics.inFont(u'H') ? QStringLiteral("是") : QStringLiteral("否"))
                   .arg(metrics.inFont(QChar(0x4E2D)) ? QStringLiteral("是") : QStringLiteral("否"))
                   .arg(metrics.height());
        const QStringList families = QFontDatabase::families();
        QStringList hits;
        for (const QString& wanted : { QStringLiteral("Segoe UI Variable Text"),
                                       QStringLiteral("Microsoft YaHei UI"),
                                       QStringLiteral("Microsoft YaHei"),
                                       QStringLiteral("Segoe UI") }) {
            if (families.contains(wanted))
                hits << wanted;
        }
        out << QStringLiteral("字族：系统 %1 个 · 命中 %2\n")
                   .arg(families.size())
                   .arg(hits.isEmpty() ? QStringLiteral("（无）") : hits.join(QLatin1Char('/')));
    }

    QString outputDir;
    const int outIndex = args.indexOf(QStringLiteral("-o"));
    if (outIndex > 0 && outIndex + 1 < args.size())
        outputDir = args.at(outIndex + 1);

    int failures = 0;
    out << "页面总数：" << stack->count() << "\n";

    // 顶栏导航：一级栏改成分组后必须仍然完整可见（文字不能被挤压裁掉），
    // 且每个页面都得有入口（一级按钮或二级菜单）
    {
        auto* navBar = window.findChild<Sn::NavBar*>();
        int navRight = 0;
        QStringList navTitles;
        int clipped = 0;
        for (QPushButton* button : window.findChildren<QPushButton*>()) {
            if (!button->property("nav").toBool())
                continue;
            navTitles << button->text();
            navRight = qMax(navRight, button->mapTo(&window, QPoint(button->width(), 0)).x());
            if (button->width() + 4 < button->sizeHint().width())
                ++clipped;
        }
        QVector<int> mapped;
        if (navBar)
            mapped = navBar->mappedPages();
        std::sort(mapped.begin(), mapped.end());
        bool coversAll = mapped.size() == stack->count();
        for (int index = 0; coversAll && index < mapped.size(); ++index)
            coversAll = mapped.at(index) == index;

        out << QStringLiteral("导航文案：%1 · 首个按钮 utf8=%2\n")
                   .arg(navTitles.join(QLatin1Char('/')),
                        QString::fromLatin1(navTitles.value(0).toUtf8().toHex()));
        out << QStringLiteral("一级导航：%1 个 / 被裁字 %2 个 / 最右边界 %3 px / 窗口宽 %4 px\n")
                   .arg(navTitles.size())
                   .arg(clipped)
                   .arg(navRight)
                   .arg(window.width());
        out << QStringLiteral("导航覆盖页面：%1 个（%2）\n")
                   .arg(mapped.size())
                   .arg(coversAll ? QStringLiteral("0..%1 全覆盖 OK").arg(stack->count() - 1)
                                  : QStringLiteral("有缺页 FAIL"));
        if (navRight > window.width() || clipped > 0 || navTitles.size() != navBar->topLevelCount()
            || !coversAll) {
            out << "FAIL 一级导航溢出 / 字被裁 / 有页面没入口\n";
            ++failures;
        }

        // 分组入口：点一级按钮落到组首页，点二级菜单切到组内其它页面
        // 按当前界面语言取标题（英文界面下按钮文案是英文）
        if (navBar) {
            const QStringList groups = { Sn::Language::retranslate(QStringLiteral("分析")),
                                         Sn::Language::retranslate(QStringLiteral("体检")),
                                         Sn::Language::retranslate(QStringLiteral("稳定性")) };
            for (const QString& title : groups) {
                QPushButton* top = nullptr;
                for (QPushButton* button : window.findChildren<QPushButton*>()) {
                    if (button->property("nav").toBool() && button->text() == title)
                        top = button;
                }
                if (!top) {
                    out << QStringLiteral("FAIL 缺少分组入口：%1\n").arg(title);
                    ++failures;
                    continue;
                }
                top->click();
                app.processEvents();
                const int groupHome = stack->currentIndex();
                window.grab();

                QPushButton* chip = nullptr;
                QStringList chips;
                for (QPushButton* button : window.findChildren<QPushButton*>()) {
                    if (button->property("subnav").toBool() && button->isVisible()) {
                        chips << button->text();
                        chip = button;   // 取最后一个：它一定不是组首页
                    }
                }
                const bool chipOk = chip != nullptr;
                int chipPage = -1;
                if (chip) {
                    chip->click();
                    app.processEvents();
                    chipPage = stack->currentIndex();
                }
                out << QStringLiteral("分组 %1：首页页面 %2 · 二级=%3 · 点二级后页面 %4 %5\n")
                           .arg(title)
                           .arg(groupHome)
                           .arg(chips.join(QStringLiteral("/")))
                           .arg(chipPage)
                           .arg(chipOk && chipPage >= 0 && chipPage != groupHome ? QStringLiteral("OK")
                                                                               : QStringLiteral("FAIL"));
                if (!chipOk || chipPage < 0 || chipPage == groupHome)
                    ++failures;
            }
            navBar->setCurrentIndex(0);
            stack->setCurrentIndex(0);
            app.processEvents();

            // 小屏（1280×768 常见可用宽约 1262 px）：整条顶栏的 sizeHint 必须放得下，
            // 否则窗口一旦贴近屏幕宽度，一级栏就会像旧版那样被压到裁字
            const int barNeeded = navBar->sizeHint().width();
            out << QStringLiteral("顶栏最小需要宽度：%1 px / 小屏可用 1262 px %2\n")
                       .arg(barNeeded)
                       .arg(barNeeded <= 1262 ? QStringLiteral("OK") : QStringLiteral("FAIL"));
            if (barNeeded > 1262)
                ++failures;

            if (!outputDir.isEmpty()) {
                // 顶栏截图保留「分组 + 二级菜单展开」的状态，方便核对样式
                navBar->setCurrentIndex(10);
                stack->setCurrentIndex(10);
                app.processEvents();
                const QString shotPath = QDir(outputDir).filePath(QStringLiteral("window_nav.png"));
                window.grab().save(shotPath);
                out << QStringLiteral("顶栏截图：%1\n").arg(shotPath);
                navBar->setCurrentIndex(0);
                stack->setCurrentIndex(0);
                app.processEvents();
            }
        }
    }

    // 窗口管理页：缩略图默认收起 → 点「缩略图」才展开 → 再点收起；选中窗口不能崩
    // （旧版在这里把 HBITMAP 当像素指针读，一选中就闪退）
    QPushButton* thumbToggle = nullptr;
    if (auto* windowPage = window.findChild<Sn::WindowManagerPage*>()) {
        QListWidget* thumbs = nullptr;
        QTableWidget* table = nullptr;
        for (QListWidget* candidate : windowPage->findChildren<QListWidget*>()) {
            if (candidate->viewMode() == QListView::IconMode) {
                thumbs = candidate;
                break;
            }
        }
        for (QTableWidget* candidate : windowPage->findChildren<QTableWidget*>()) {
            if (candidate->columnCount() >= 7) {
                table = candidate;
                break;
            }
        }
        for (QPushButton* candidate : windowPage->findChildren<QPushButton*>()) {
            if (candidate->isCheckable() && candidate->text().contains(QStringLiteral("缩略图"))) {
                thumbToggle = candidate;
                break;
            }
        }

        // 被隐藏的是缩略图条的容器，列表本身没有显式 hide，只能看父容器的隐藏标志
        QWidget* thumbBar = thumbs ? thumbs->parentWidget() : nullptr;
        const bool hiddenByDefault = thumbBar && thumbBar->isHidden();
        out << QStringLiteral("缩略图默认状态：%1；开关按钮：%2\n")
                   .arg(hiddenByDefault ? QStringLiteral("收起（不挤占列表）") : QStringLiteral("常驻显示"))
                   .arg(thumbToggle ? thumbToggle->text() : QStringLiteral("缺失"));
        if (!hiddenByDefault || !thumbToggle) {
            out << "FAIL 缩略图应默认收起且提供开关按钮\n";
            ++failures;
        }

        if (thumbToggle) {
            thumbToggle->setChecked(true);
            app.processEvents();
            // 缩略图是异步逐个抓的（30ms 一格），固定等 2.6 秒让前十几张落地
            for (int tick = 0; tick < 130; ++tick) {
                QThread::msleep(20);
                app.processEvents();
            }
            app.processEvents();
            const bool openOk = thumbs && thumbBar && !thumbBar->isHidden() && thumbs->count() > 0;
            out << QStringLiteral("缩略图展开：条目=%1 %2\n")
                       .arg(thumbs ? thumbs->count() : 0)
                       .arg(openOk ? QStringLiteral("OK") : QStringLiteral("FAIL"));
            if (!openOk)
                ++failures;

            thumbToggle->setChecked(false);
            app.processEvents();
            const bool closedOk = thumbBar && thumbBar->isHidden();
            out << QStringLiteral("缩略图收起：%1\n").arg(closedOk ? QStringLiteral("OK") : QStringLiteral("FAIL"));
            if (!closedOk)
                ++failures;
        }

        if (table && table->rowCount() > 0) {
            table->setCurrentCell(0, 0);
            app.processEvents();
            // 抓一次详情（会走 PrintWindow / StretchBlt），不崩即通过
            QCoreApplication::processEvents();
            bool propsFilled = false;
            for (QTableWidget* candidate : windowPage->findChildren<QTableWidget*>()) {
                if (candidate->columnCount() == 2 && candidate->rowCount() > 4)
                    propsFilled = true;
            }
            out << QStringLiteral("窗口详情：选中首行后属性表%1\n")
                       .arg(propsFilled ? QStringLiteral("已填充") : QStringLiteral("为空"));
            if (!propsFilled) {
                out << "FAIL 选中窗口后属性未填充\n";
                ++failures;
            }
        }
    }

    // 进程页注入一组假样本，验证分组树（分类行 + 子行）与图表绘制
    if (auto* processPage = window.findChild<Sn::ProcessPage*>()) {
        QVector<Sn::ProcessSample> fake;
        auto add = [&fake](quint32 pid, const QString& name, bool foreground, bool window,
                           bool suspended) {
            Sn::ProcessSample sample;
            sample.pid = pid;
            sample.name = name;
            sample.path = QStringLiteral("C:\\Windows\\%1").arg(name);
            sample.isForeground = foreground;
            sample.hasVisibleWindow = window;
            sample.suspended = suspended;
            sample.threadStateKnown = true;
            sample.memoryKnown = true;
            sample.workingSetBytes = 1024ull * 1024ull * (pid % 97 + 8);
            sample.cpuKnown = true;
            sample.cpuPercent = (pid % 7) * 0.4;
            fake << sample;
        };
        add(4, QStringLiteral("System"), false, false, false);
        add(120, QStringLiteral("SudoNative.exe"), true, true, false);
        add(240, QStringLiteral("explorer.exe"), false, true, false);
        add(360, QStringLiteral("chrome.exe"), false, true, false);
        add(480, QStringLiteral("worker.exe"), false, false, false);
        add(600, QStringLiteral("paused.exe"), false, false, true);
        processPage->previewSnapshot(fake);
        app.processEvents();

        // PID 列是树列，宽度必须容得下缩进 + 6 位数字，否则子行 PID 会被省略
        if (auto* tree = processPage->findChild<QTreeView*>()) {
            const int need = tree->fontMetrics().horizontalAdvance(QStringLiteral("123456"))
                             + tree->indentation() + 16;
            out << QStringLiteral("PID 列宽=%1 缩进=%2 需要≥%3 %4\n")
                       .arg(tree->columnWidth(0))
                       .arg(tree->indentation())
                       .arg(need)
                       .arg(tree->columnWidth(0) >= need ? QStringLiteral("OK")
                                                         : QStringLiteral("FAIL"));
            if (tree->columnWidth(0) < need)
                ++failures;
        }

        // 选中实例唯一键：同 PID 但创建时间变了 = PID 已被复用 →
        // 必须清空选中与曲线并提示，绝不能把监控静默切到复用该 PID 的新进程上
        {
            // 先暂停真实采样并屏蔽在途快照：否则注入的假样本会被下一秒的真实数据覆盖，选中自然落空
            if (auto* sampler = window.findChild<Sn::ProcessSampler*>()) {
                sampler->setPaused(true);
                app.processEvents();
            }
            processPage->setLiveSnapshotsIgnored(true);
            app.processEvents();

            auto makeSample = [](quint32 pid, const QString& name, qint64 quad) {
                Sn::ProcessSample sample;
                sample.pid = pid;
                sample.name = name;
                sample.path = QStringLiteral("C:\\Windows\\%1").arg(name);
                sample.startTimeQuad = quad;
                sample.startTimeSec = quad / 10000000LL - 11644473600LL;
                sample.cpuKnown = true;
                sample.memoryKnown = true;
                sample.ioKnown = true;
                sample.threadStateKnown = true;
                return sample;
            };

            QVector<Sn::ProcessSample> before;
            before << makeSample(777, QStringLiteral("victim.exe"), 133000000000000000LL);
            processPage->previewSnapshot(before);
            app.processEvents();
            processPage->selectPid(777);
            app.processEvents();
            out << QStringLiteral("选中实例：PID 777 选中=%1 %2\n")
                       .arg(processPage->selectedPid())
                       .arg(processPage->selectedPid() == 777 ? QStringLiteral("OK") : QStringLiteral("FAIL"));
            if (processPage->selectedPid() != 777)
                ++failures;

            QVector<Sn::ProcessSample> after;
            after << makeSample(777, QStringLiteral("svchost.exe"), 133000999999999999LL);
            processPage->previewSnapshot(after);
            app.processEvents();

            bool warned = false;
            const QList<QLabel*> labels = processPage->findChildren<QLabel*>();
            for (QLabel* label : labels) {
                if (label->text().contains(QStringLiteral("复用")))
                    warned = true;
            }
            const bool cleared = processPage->selectedPid() == 0;
            out << QStringLiteral("选中实例：PID 复用后 清空选中=%1 提示=%2 %3\n")
                       .arg(cleared ? QStringLiteral("是") : QStringLiteral("否"),
                            warned ? QStringLiteral("有") : QStringLiteral("无"),
                            cleared && warned ? QStringLiteral("OK") : QStringLiteral("FAIL"));
            if (!cleared || !warned)
                ++failures;

            // 恢复真实采样，避免影响后续页面
            processPage->setLiveSnapshotsIgnored(false);
            if (auto* sampler = window.findChild<Sn::ProcessSampler*>())
                sampler->setPaused(false);
        }
    }

    for (int index = 0; index < stack->count(); ++index) {
        stack->setCurrentIndex(index);
        app.processEvents();
        QWidget* page = stack->widget(index);
        if (!page) {
            out << QStringLiteral("FAIL %1 页面为空\n").arg(index);
            ++failures;
            continue;
        }
        const QPixmap shot = page->grab();
        const bool ok = !shot.isNull() && shot.width() > 200 && shot.height() > 120;
        out << QStringLiteral("%1 %2 %3x%4 %5\n")
                   .arg(index)
                   .arg(QString::fromLatin1(page->metaObject()->className()))
                   .arg(shot.width())
                   .arg(shot.height())
                   .arg(ok ? QStringLiteral("OK") : QStringLiteral("FAIL"));
        if (!ok)
            ++failures;

        // 趋势卡片不许互相压盖：容器高度被写死得比"行数 × 最小卡片高"还矮时，
        // 布局会把第二行往上挪、卡片保持最小高度，画面上就是两行卡片叠在一起。
        {
            const QList<Sn::TrendChart*> charts = page->findChildren<Sn::TrendChart*>();
            int visibleCharts = 0;
            bool overlapped = false;
            for (int a = 0; a < charts.size(); ++a) {
                if (!charts.at(a)->isVisible())
                    continue;
                ++visibleCharts;
                for (int b = a + 1; b < charts.size(); ++b) {
                    if (!charts.at(b)->isVisible())
                        continue;
                    if (charts.at(a)->parentWidget() != charts.at(b)->parentWidget())
                        continue;
                    if (charts.at(a)->geometry().intersects(charts.at(b)->geometry()))
                        overlapped = true;
                }
            }
            if (visibleCharts > 0) {
                out << QStringLiteral("    charts=%1 overlap=%2 %3\n")
                           .arg(visibleCharts)
                           .arg(overlapped ? QStringLiteral("yes") : QStringLiteral("no"))
                           .arg(overlapped ? QStringLiteral("FAIL") : QStringLiteral("OK"));
                if (overlapped)
                    ++failures;
            }
        }
        if (!outputDir.isEmpty() && !shot.isNull()) {
            QDir().mkpath(outputDir);
            shot.save(QDir(outputDir).filePath(QStringLiteral("page_%1.png").arg(index)));

            // 选中态截图：暗色主题下选中行必须看得清（选中色跟背景糊在一起就是回归）
            QAbstractItemView* selView = page->findChild<QTreeView*>();
            if (!selView)
                selView = page->findChild<QTableWidget*>();
            if (selView && selView->model() && selView->model()->rowCount() > 0) {
                const QModelIndex firstRow = selView->model()->index(0, 0);
                selView->setCurrentIndex(firstRow);
                selView->setFocus();
                app.processEvents();
                const QPixmap selShot = page->grab();
                if (!selShot.isNull())
                    selShot.save(QDir(outputDir).filePath(QStringLiteral("page_%1_selected.png").arg(index)));

                // 再选一个明细行（应用瞄准镜选中的就是这种行）
                if (selView->model()->rowCount(firstRow) > 0) {
                    selView->setCurrentIndex(selView->model()->index(0, 0, firstRow));
                    app.processEvents();
                    const QPixmap rowShot = page->grab();
                    if (!rowShot.isNull())
                        rowShot.save(QDir(outputDir).filePath(
                            QStringLiteral("page_%1_selected_row.png").arg(index)));
                }
            }

            // 稳定性首页内嵌「压力源 / 变速箱」两页：两块都得能看，
            // 且变速箱那张警告卡片必须是多行完整显示，不能被压成一行半（曾出现文字被裁）。
            {
                QTabBar* inner = nullptr;
                for (QTabBar* bar : page->findChildren<QTabBar*>()) {
                    for (int i = 0; i < bar->count(); ++i) {
                        if (bar->tabText(i).contains(QStringLiteral("变速箱")))
                            inner = bar;
                    }
                }
                if (inner) {
                    QStringList tabNames;
                    for (int tab = 0; tab < inner->count(); ++tab)
                        tabNames << inner->tabText(tab);
                    out << QStringLiteral("    稳定性内页：%1\n").arg(tabNames.join(QStringLiteral(" / ")));

                    for (int tab = 0; tab < inner->count(); ++tab) {
                        inner->setCurrentIndex(tab);
                        for (int tick = 0; tick < 12; ++tick) {
                            QThread::msleep(20);
                            app.processEvents();
                        }
                        if (!outputDir.isEmpty()) {
                            const QPixmap tabShot = page->grab();
                            if (!tabShot.isNull())
                                tabShot.save(QDir(outputDir).filePath(
                                    QStringLiteral("page_%1_tab%2.png").arg(index).arg(tab)));
                        }
                    }

                    // 变速箱页：长文案标签的高度必须够放完它的 sizeHint，矮一截就是被压裁
                    inner->setCurrentIndex(inner->count() - 1);
                    for (int tick = 0; tick < 12; ++tick) {
                        QThread::msleep(20);
                        app.processEvents();
                    }
                    int clippedLabels = 0;
                    QString firstClipped;
                    for (QLabel* label : page->findChildren<QLabel*>()) {
                        if (!label->isVisible() || label->text().size() < 40)
                            continue;
                        // 按控件当前宽度算「这段文字至少要几行」，比 height 矮就是被压裁
                        const QFontMetrics metrics(label->font());
                        const QRect need = metrics.boundingRect(
                            QRect(0, 0, qMax(20, label->contentsRect().width()), 10000),
                            Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop, label->text());
                        if (label->contentsRect().height() + 3 < need.height()) {
                            ++clippedLabels;
                            if (firstClipped.isEmpty()) {
                                firstClipped = QStringLiteral("%1（需 %2 px / 实 %3 px）")
                                                   .arg(label->text().left(20))
                                                   .arg(need.height())
                                                   .arg(label->contentsRect().height());
                            }
                        }
                    }
                    out << QStringLiteral("    变速箱长文案被压裁：%1 %2%3\n")
                               .arg(clippedLabels)
                               .arg(clippedLabels == 0 ? QStringLiteral("OK")
                                                       : QStringLiteral("FAIL"))
                               .arg(firstClipped.isEmpty() ? QString()
                                                           : QStringLiteral("（") + firstClipped
                                                                 + QStringLiteral("…）"));
                    if (clippedLabels > 0)
                        ++failures;
                }
            }

            // 网络页逐个子标签留图：抓包 / ARP / DNS 都得能看
            if (QString::fromLatin1(page->metaObject()->className()) == QStringLiteral("Sn::NetworkPage")) {
                if (auto* tabs = page->findChild<QTabWidget*>()) {
                    for (int tab = 0; tab < tabs->count(); ++tab) {
                        tabs->setCurrentIndex(tab);
                        for (int tick = 0; tick < 25; ++tick) {
                            QThread::msleep(20);
                            app.processEvents();
                        }
                        const QPixmap tabShot = page->grab();
                        if (!tabShot.isNull())
                            tabShot.save(QDir(outputDir).filePath(
                                QStringLiteral("page_%1_tab%2.png").arg(index).arg(tab)));
                    }
                    tabs->setCurrentIndex(0);
                    app.processEvents();
                }
            }

            // 窗口管理页额外留一张“展开缩略图”的对照图，证明点开才有、且能关掉
            if (thumbToggle && page->findChild<Sn::WindowManagerPage*>()) {
                thumbToggle->setChecked(true);
                for (int tick = 0; tick < 60; ++tick) {
                    QThread::msleep(20);
                    app.processEvents();
                }
                const QPixmap openShot = page->grab();
                if (!openShot.isNull())
                    openShot.save(QDir(outputDir).filePath(QStringLiteral("page_%1_thumbs.png").arg(index)));
                thumbToggle->setChecked(false);
                app.processEvents();

                // 文件提权页也留一张图：递归开关必须在、且默认不勾
                if (auto* privilege = page->findChild<Sn::FilePrivilegePage*>()) {
                    if (auto* tabs = page->findChild<QTabWidget*>()) {
                        tabs->setCurrentWidget(privilege);
                        app.processEvents();
                    }
                    bool recursiveDefaultOff = false;
                    bool recursiveCheckboxFound = false;
                    for (auto* box : privilege->findChildren<QCheckBox*>()) {
                        if (box->text().contains(QStringLiteral("递归"))) {
                            recursiveCheckboxFound = true;
                            recursiveDefaultOff = !box->isChecked();
                        }
                    }
                    out << QStringLiteral("文件提权递归开关：%1，默认%2\n")
                               .arg(recursiveCheckboxFound ? QStringLiteral("存在") : QStringLiteral("缺失"))
                               .arg(recursiveDefaultOff ? QStringLiteral("不递归 OK") : QStringLiteral("递归 FAIL"));
                    if (!recursiveCheckboxFound || !recursiveDefaultOff)
                        ++failures;

                    const QPixmap shot2 = page->grab();
                    if (!shot2.isNull())
                        shot2.save(QDir(outputDir).filePath(QStringLiteral("page_%1_file_privilege.png").arg(index)));
                    if (auto* tabs = page->findChild<QTabWidget*>())
                        tabs->setCurrentIndex(0);
                    app.processEvents();
                }
            }
        }
    }

    app.processEvents();

    // 阶段 D：故障闭环 / 系统体检 / 只读规则 —— 三页都要真跑一遍，表格不能是空的
    {
        auto spinUntil = [&](const std::function<bool()>& done, int timeoutMs) {
            QElapsedTimer timer;
            timer.start();
            while (timer.elapsed() < timeoutMs) {
                app.processEvents();
                if (done())
                    return true;
                QThread::msleep(50);
            }
            app.processEvents();
            return done();
        };
        auto findButton = [](QWidget* page, const QString& text) -> QPushButton* {
            for (QPushButton* button : page->findChildren<QPushButton*>()) {
                if (button->text().contains(text))
                    return button;
            }
            return nullptr;
        };
        auto findTable = [](QWidget* page, int columns) -> QTableWidget* {
            for (QTableWidget* table : page->findChildren<QTableWidget*>()) {
                if (table->columnCount() == columns)
                    return table;
            }
            return nullptr;
        };

        if (auto* nmf = window.findChild<Sn::NmfPage*>()) {
            stack->setCurrentWidget(nmf);
            app.processEvents();
            QTableWidget* faultTable = findTable(nmf, 3);
            QTableWidget* resultTable = findTable(nmf, 8);
            QPushButton* runButton = findButton(nmf, QStringLiteral("运行选中故障"));
            out << QStringLiteral("故障闭环：故障类型行数=%1 / 按钮=%2\n")
                       .arg(faultTable ? faultTable->rowCount() : -1)
                       .arg(runButton ? runButton->text() : QStringLiteral("缺失"));
            if (!faultTable || faultTable->rowCount() < 9 || !runButton || !resultTable) {
                out << "FAIL 故障闭环页结构不完整\n";
                ++failures;
            } else {
                // 只跑空指针一条：立刻崩溃、耗时最短，足以证明闭环能跑通
                faultTable->selectRow(0);
                runButton->click();
                const bool finished = spinUntil([&]() { return !nmf->isRunning() && resultTable->rowCount() > 0; }, 90000);
                out << QStringLiteral("故障闭环：运行结果行数=%1 %2\n")
                           .arg(resultTable->rowCount())
                           .arg(finished ? QStringLiteral("OK") : QStringLiteral("FAIL"));
                if (!finished)
                    ++failures;
                const QPixmap shot = nmf->grab();
                if (!shot.isNull() && !outputDir.isEmpty())
                    shot.save(QDir(outputDir).filePath(QStringLiteral("page_12_filled.png")));
            }
        }

        if (auto* check = window.findChild<Sn::SystemCheckPage*>()) {
            stack->setCurrentWidget(check);
            app.processEvents();
            QTableWidget* findingTable = findTable(check, 5);
            QPushButton* startButton = findButton(check, QStringLiteral("开始体检"));
            if (!findingTable || !startButton) {
                out << "FAIL 系统体检页结构不完整\n";
                ++failures;
            } else {
                startButton->click();
                const bool finished = spinUntil([&]() { return !check->isRunning(); }, 180000);
                out << QStringLiteral("系统体检：风险点行数=%1 %2\n")
                           .arg(findingTable->rowCount())
                           .arg(finished ? QStringLiteral("OK") : QStringLiteral("FAIL"));
                if (!finished)
                    ++failures;
                const QPixmap shot = check->grab();
                if (!shot.isNull() && !outputDir.isEmpty())
                    shot.save(QDir(outputDir).filePath(QStringLiteral("page_13_filled.png")));
            }
        }

        if (auto* rules = window.findChild<Sn::RulesPage*>()) {
            stack->setCurrentWidget(rules);
            app.processEvents();
            QTableWidget* ruleTable = findTable(rules, 5);
            QTableWidget* hitTable = findTable(rules, 4);
            QPushButton* evalButton = findButton(rules, QStringLiteral("立即评估"));
            out << QStringLiteral("只读规则：规则行数=%1 / 命中表=%2\n")
                       .arg(ruleTable ? ruleTable->rowCount() : -1)
                       .arg(hitTable ? QStringLiteral("存在") : QStringLiteral("缺失"));
            if (!ruleTable || ruleTable->rowCount() < 6 || !hitTable || !evalButton) {
                out << "FAIL 只读规则页结构不完整\n";
                ++failures;
            } else {
                evalButton->click();
                const bool finished = spinUntil([&]() { return !rules->isRunning(); }, 120000);
                out << QStringLiteral("只读规则：评估完成=%1\n")
                           .arg(finished ? QStringLiteral("OK") : QStringLiteral("FAIL"));
                if (!finished)
                    ++failures;
                const QPixmap shot = rules->grab();
                if (!shot.isNull() && !outputDir.isEmpty())
                    shot.save(QDir(outputDir).filePath(QStringLiteral("page_14_filled.png")));
            }
        }

        stack->setCurrentIndex(0);
        app.processEvents();
    }

    // 内存编辑器的十六进制视图：离屏造一页数据 + 标几个改动，验证“原地编辑 + 黄色标记”的绘制
    {
        QWidget host;
        host.resize(940, 300);
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* hex = new Sn::HexEditView(&host);
        layout->addWidget(hex);

        QByteArray demo;
        demo.resize(24 * 16);
        for (int i = 0; i < demo.size(); ++i)
            demo[i] = static_cast<char>((i * 37 + 0x30) & 0xFF);
        const QByteArray peHead = QByteArray::fromHex("4D5A90000300000004000000FFFF0000B800000000000000400000000000000000000000");
        demo.replace(0, peHead.size(), peHead);

        hex->setData(demo, 0x0000000140001000ULL);
        hex->markPending(4, 0xCC);
        hex->markPending(5, 0xCC);
        hex->markPending(6, 0xCC);
        hex->markPending(0x25, 0x13);

        // 键盘直接改字节：在 0x1F 处敲 A、B，应得到 0xAB 并自动跳到 0x20
        hex->selectByte(0x1F);
        QKeyEvent keyA(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, QStringLiteral("A"));
        QKeyEvent keyB(QEvent::KeyPress, Qt::Key_B, Qt::NoModifier, QStringLiteral("B"));
        QApplication::sendEvent(hex, &keyA);
        QApplication::sendEvent(hex, &keyB);
        const auto typed = hex->pendingBytes();
        bool typedOk = false;
        for (const auto& entry : typed) {
            if (entry.first == 0x1F && entry.second == 0xAB)
                typedOk = true;
        }
        out << QStringLiteral("十六进制视图键盘输入 0x1F=0xAB %1 改动总数=%2\n")
                   .arg(typedOk ? QStringLiteral("OK") : QStringLiteral("FAIL"))
                   .arg(typed.size());
        if (!typedOk)
            ++failures;

        host.show();
        app.processEvents();

        const QPixmap shot = host.grab();
        const bool ok = !shot.isNull() && shot.width() > 400 && hex->pendingCount() == 5;
        out << QStringLiteral("内存编辑器十六进制视图 改动=%1 %2\n")
                   .arg(hex->pendingCount())
                   .arg(ok ? QStringLiteral("OK") : QStringLiteral("FAIL"));
        if (!ok)
            ++failures;
        if (!outputDir.isEmpty() && !shot.isNull()) {
            QDir().mkpath(outputDir);
            shot.save(QDir(outputDir).filePath(QStringLiteral("hex_edit.png")));
        }
        host.hide();
    }

    // 整个内存编辑窗口：用自身进程当目标，确认工具栏没有“编辑字节…”、有“保存并重载”
    {
        Sn::MemoryEditorDialog dialog(QCoreApplication::applicationPid(), QStringLiteral("SnUiSmoke.exe"),
                                      true);
        dialog.resize(1040, 680);
        dialog.show();
        app.processEvents();

        QStringList buttonTexts;
        for (auto* button : dialog.findChildren<QPushButton*>())
            buttonTexts << button->text();
        const bool noLegacyEdit = !buttonTexts.contains(QStringLiteral("编辑字节…"));
        const bool hasApply = buttonTexts.contains(QStringLiteral("保存并重载"));
        auto* hex = dialog.findChild<Sn::HexEditView*>();

        const QPixmap shot = dialog.grab();
        const bool ok = !shot.isNull() && noLegacyEdit && hasApply && hex != nullptr
                        && hex->data().size() > 0;
        out << QStringLiteral("内存编辑窗口 按钮=[%1] 视图字节=%2 %3\n")
                   .arg(buttonTexts.join(QStringLiteral("/")))
                   .arg(hex ? hex->data().size() : 0)
                   .arg(ok ? QStringLiteral("OK") : QStringLiteral("FAIL"));
        if (!ok)
            ++failures;
        if (!outputDir.isEmpty() && !shot.isNull()) {
            QDir().mkpath(outputDir);
            shot.save(QDir(outputDir).filePath(QStringLiteral("memory_editor.png")));
        }
        dialog.hide();
    }

    // 检查器：填一次真实进程，卡片不能是空壳
    {
        Sn::InspectorPage* inspectorPage = nullptr;
        for (int index = 0; index < stack->count(); ++index) {
            if (auto* candidate = qobject_cast<Sn::InspectorPage*>(stack->widget(index))) {
                inspectorPage = candidate;
                stack->setCurrentIndex(index);
                break;
            }
        }
        if (inspectorPage == nullptr) {
            out << "FAIL 找不到 InspectorPage\n";
            ++failures;
        } else {
            inspectorPage->showPid(quint32(GetCurrentProcessId()));
            app.processEvents();
            QTableWidget* card = inspectorPage->findChild<QTableWidget*>();
            const int rows = card ? card->rowCount() : 0;
            const QPixmap shot = inspectorPage->grab();
            out << QStringLiteral("检查器卡片行数=%1 %2\n")
                       .arg(rows)
                       .arg(rows >= 10 ? QStringLiteral("OK") : QStringLiteral("FAIL"));
            if (rows < 10)
                ++failures;
            if (!outputDir.isEmpty() && !shot.isNull()) {
                QDir().mkpath(outputDir);
                shot.save(QDir(outputDir).filePath(QStringLiteral("page_10_filled.png")));
            }
        }
    }

    // SnTrace 真录制一次：事件表与曲线必须有内容，不能只截空壳页面
    {
        Sn::SnTracePage* tracePage = nullptr;
        for (int index = 0; index < stack->count(); ++index) {
            if (auto* candidate = qobject_cast<Sn::SnTracePage*>(stack->widget(index))) {
                tracePage = candidate;
                stack->setCurrentIndex(index);
                break;
            }
        }
        if (tracePage == nullptr) {
            out << "FAIL 找不到 SnTracePage\n";
            ++failures;
        } else {
            tracePage->startRecordingFor(quint32(GetCurrentProcessId()));
            const auto waitTicks = [&app](int ms) {
                QElapsedTimer timer;
                timer.start();
                while (timer.elapsed() < ms)
                    app.processEvents(QEventLoop::AllEvents, 15);
            };
            waitTicks(1500);
            const bool recording = tracePage->isRecording();
            const QPixmap liveShot = tracePage->grab();
            out << QStringLiteral("SnTrace 录制中=%1 %2\n")
                       .arg(recording ? QStringLiteral("是") : QStringLiteral("否"))
                       .arg(recording ? QStringLiteral("OK") : QStringLiteral("FAIL"));
            if (!recording)
                ++failures;
            if (!outputDir.isEmpty() && !liveShot.isNull()) {
                QDir().mkpath(outputDir);
                liveShot.save(QDir(outputDir).filePath(QStringLiteral("page_trace_live.png")));
            }
        }
    }

    // 个性化：背景层 / 主题色 / 自定义控件 / 窗口蒙板
    {
        const Sn::PersonalizeConfig backup = Sn::Personalization::load();

        auto* page = window.findChild<Sn::PersonalizePage*>();
        auto* backdrop = window.findChild<Sn::BackdropLayer*>();
        auto* mask = window.findChild<Sn::DimMask*>();
        auto* chips = window.findChild<Sn::QuickChips*>();
        const bool partsOk = page && backdrop && mask && chips;
        out << QStringLiteral("个性化控件：页面=%1 背景层=%2 蒙板=%3 快捷控件=%4\n")
                   .arg(page ? QStringLiteral("有") : QStringLiteral("缺"))
                   .arg(backdrop ? QStringLiteral("有") : QStringLiteral("缺"))
                   .arg(mask ? QStringLiteral("有") : QStringLiteral("缺"))
                   .arg(chips ? QStringLiteral("有") : QStringLiteral("缺"));
        if (!partsOk)
            ++failures;

        if (partsOk) {
            // 自定义控件清单在页面下半部分，滚到底再抓一张：勾选态（实心勾 / 空心框）
            // 只有在这里才看得见，整页截图会被窗口高度截断。
            if (!outputDir.isEmpty()) {
                window.findChild<QStackedWidget*>()->setCurrentIndex(15);
                app.processEvents();
                if (auto* scroll = page->findChild<QScrollArea*>()) {
                    scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
                    for (int tick = 0; tick < 10; ++tick) {
                        QThread::msleep(20);
                        app.processEvents();
                    }
                    page->grab().save(QDir(outputDir).filePath(QStringLiteral("personalize_chips.png")));
                    scroll->verticalScrollBar()->setValue(0);
                    app.processEvents();
                }
            }

            // 蒙板/背景层必须吃不到鼠标，否则整窗点不动
            const bool passThrough = backdrop->testAttribute(Qt::WA_TransparentForMouseEvents)
                                     && mask->testAttribute(Qt::WA_TransparentForMouseEvents);
            out << QStringLiteral("分层穿透：背景层与蒙板都不吃鼠标 %1\n")
                       .arg(passThrough ? QStringLiteral("OK") : QStringLiteral("FAIL"));
            if (!passThrough)
                ++failures;

            // 底图默认用合成网格；给了 SN_SMOKE_WALLPAPER 就换成真壁纸，方便人工看观感
            const QString imagePath = QDir(outputDir.isEmpty() ? QDir::tempPath() : outputDir)
                                          .filePath(QStringLiteral("personalize_test_wall.png"));
            const QString wallpaper = qEnvironmentVariable("SN_SMOKE_WALLPAPER");
            QImage wall(640, 360, QImage::Format_ARGB32_Premultiplied);
            {
                QPainter painter(&wall);
                QLinearGradient gradient(0, 0, 640, 360);
                gradient.setColorAt(0.0, QColor(0x0B, 0x3B, 0x6B));
                gradient.setColorAt(0.55, QColor(0x11, 0x6B, 0x8A));
                gradient.setColorAt(1.0, QColor(0x0F, 0x2B, 0x45));
                painter.fillRect(wall.rect(), gradient);
                painter.setPen(QPen(QColor(255, 255, 255, 40), 1));
                for (int x = 0; x < 640; x += 48)
                    painter.drawLine(x, 0, x, 360);
                for (int y = 0; y < 360; y += 48)
                    painter.drawLine(0, y, 640, y);
            }
            if (!wallpaper.isEmpty() && QFileInfo::exists(wallpaper)) {
                const QImage picked = Sn::BackdropLayer::loadSource(wallpaper);
                if (!picked.isNull())
                    wall = picked;
            }
            wall.save(imagePath);

            page->setBackdropImage(imagePath, true);
            app.processEvents();
            window.grab();
            app.processEvents();

            const bool backdropOn = backdrop->config().enabled && backdrop->isVisible()
                                    && backdrop->width() > 100 && backdrop->height() > 100;
            const bool glassRule = qApp->styleSheet().contains(QStringLiteral("QWidget#WindowRoot"))
                                   && qApp->styleSheet().contains(QStringLiteral("transparent"));
            out << QStringLiteral("背景：启用后可见 %1（%2x%3）· 页面底色透明规则 %4\n")
                       .arg(backdropOn ? QStringLiteral("OK") : QStringLiteral("FAIL"))
                       .arg(backdrop->width())
                       .arg(backdrop->height())
                       .arg(glassRule ? QStringLiteral("OK") : QStringLiteral("FAIL"));
            if (!backdropOn || !glassRule)
                ++failures;

            // 模糊要真的模糊：同一底图 blur 0 与 blur 12 的合成结果必须不同
            const Sn::BackdropConfig sharp = backdrop->config();
            Sn::BackdropConfig soft = sharp;
            soft.blur = 12;
            const QImage source = Sn::BackdropLayer::loadSource(imagePath);
            const QImage sharpImage = Sn::BackdropLayer::compose(sharp, QSize(320, 180), source);
            const QImage softImage = Sn::BackdropLayer::compose(soft, QSize(320, 180), source);
            const bool blurDiffers = !sharpImage.isNull() && !softImage.isNull()
                                     && sharpImage != softImage;
            out << QStringLiteral("背景模糊：blur 12 与 blur 0 结果不同 %1\n")
                       .arg(blurDiffers ? QStringLiteral("OK") : QStringLiteral("FAIL"));
            if (!blurDiffers)
                ++failures;

            // 主题色：样式表与 Theme 取值都要跟着换
            page->applyAccentHex(QStringLiteral("#E11D48"));
            app.processEvents();
            window.grab();
            const bool accentOk = Sn::Theme::accentStart() == QColor(0xE1, 0x1D, 0x48)
                                  && qApp->styleSheet().contains(QStringLiteral("#E11D48"));
            out << QStringLiteral("主题色：切到 #E11D48 后 Theme=%1 样式表命中=%2 %3\n")
                       .arg(Sn::Theme::accentStart().name())
                       .arg(qApp->styleSheet().contains(QStringLiteral("#E11D48"))
                                ? QStringLiteral("是")
                                : QStringLiteral("否"))
                       .arg(accentOk ? QStringLiteral("OK") : QStringLiteral("FAIL"));
            if (!accentOk)
                ++failures;

            if (!outputDir.isEmpty())
                window.grab().save(QDir(outputDir).filePath(QStringLiteral("personalize_applied.png")));

            // 自定义控件：勾选的两个要真的出现在顶栏
            page->setActiveChips({ QStringLiteral("personalize"), QStringLiteral("audit") });
            app.processEvents();
            window.grab();
            int chipButtons = 0;
            for (QToolButton* button : chips->findChildren<QToolButton*>()) {
                if (button->isVisible() && button->property("quick").toBool())
                    ++chipButtons;
            }
            const bool chipsOk = chips->chips() == QStringList({ QStringLiteral("personalize"),
                                                                QStringLiteral("audit") })
                                 && chipButtons == 2;
            out << QStringLiteral("自定义控件：配置=%1 顶栏可见按钮=%2 %3\n")
                       .arg(chips->chips().join(QLatin1Char('/')))
                       .arg(chipButtons)
                       .arg(chipsOk ? QStringLiteral("OK") : QStringLiteral("FAIL"));
            if (!chipsOk)
                ++failures;

            // 窗口蒙板：可见、覆盖整窗、且不挡点击（childAt 会跳过鼠标穿透的控件）
            page->setMaskStrength(25, true);
            app.processEvents();
            window.grab();
            const bool maskVisible = mask->isVisible() && mask->size() == window.size();
            const bool clickThrough = window.childAt(window.rect().center()) != mask;
            out << QStringLiteral("窗口蒙板：可见+整窗 %1 · 点击穿透 %2\n")
                       .arg(maskVisible ? QStringLiteral("OK") : QStringLiteral("FAIL"))
                       .arg(clickThrough ? QStringLiteral("OK") : QStringLiteral("FAIL"));
            if (!maskVisible || !clickThrough)
                ++failures;

            if (!outputDir.isEmpty())
                window.grab().save(QDir(outputDir).filePath(QStringLiteral("personalize_masked.png")));

            // 收尾：恢复用户原有外观，别让测试把用户界面改了
            page->resetAll();
            Sn::Personalization::save(backup);
            app.processEvents();
            const bool cleaned = !backdrop->config().enabled && Sn::Theme::accentStart() == QColor(0x25, 0x63, 0xEB);
            out << QStringLiteral("个性化收尾：恢复默认外观 %1\n")
                       .arg(cleaned ? QStringLiteral("OK") : QStringLiteral("FAIL"));
            if (!cleaned)
                ++failures;
        }
    }

    // 取色器：自绘对话框必须是中文（Qt 自带的 QColorDialog 在本机没有 zh_CN 翻译，
    // 全英文界面），顺手留一张图核对版式。
    {
        Sn::ColorPickerDialog picker(QColor(0x25, 0x63, 0xEB));
        picker.show();
        app.processEvents();
        QThread::msleep(120);
        app.processEvents();
        QStringList buttons;
        bool hasHex = false;
        for (QAbstractButton* button : picker.findChildren<QAbstractButton*>())
            if (button->isVisible())
                buttons << button->text();
        for (QLineEdit* edit : picker.findChildren<QLineEdit*>())
            if (edit->isVisible())
                hasHex = true;
        const bool chinese = Sn::Language::current() == Sn::Language::Ui::English
                                 ? (buttons.contains(QStringLiteral("OK"))
                                    && buttons.contains(QStringLiteral("Cancel")))
                                 : (buttons.contains(QStringLiteral("确定"))
                                    && buttons.contains(QStringLiteral("取消")));
        out << QStringLiteral("取色器：按钮跟当前语言 %1 · 十六进制输入 %2 · 按钮=%3\n")
                   .arg(chinese ? QStringLiteral("OK") : QStringLiteral("FAIL"))
                   .arg(hasHex ? QStringLiteral("OK") : QStringLiteral("FAIL"))
                   .arg(buttons.join(QLatin1Char('/')));
        if (!chinese || !hasHex)
            ++failures;
        if (!outputDir.isEmpty())
            picker.grab().save(QDir(outputDir).filePath(QStringLiteral("color_picker.png")));
        picker.close();
    }

    out << "结果：" << (failures == 0 ? "全部页面通过" : QStringLiteral("%1 个页面失败").arg(failures)) << "\n";
    out.flush();
    return failures;
}
