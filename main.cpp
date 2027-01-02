#include <QApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QIcon>
#include <QLinearGradient>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QRadialGradient>
#include <QStyleFactory>
#include <QThread>
#include <QTimer>

#include "Core/KernelLink.h"
#include "Core/Language.h"
#include "Core/Privilege.h"
#include "Core/Settings.h"
#include "Core/Types.h"
#include "UI/Dialogs.h"
#include "UI/GlassHelper.h"
#include "UI/MainWindow.h"
#include "UI/SplashView.h"
#include "UI/StartupDialog.h"
#include "UI/Theme.h"

namespace {

constexpr int kSplashWidth = 680;
constexpr int kSplashHeight = 400;

// 暗黑十六进制编辑器水印：地址列 + 16 列字节 + ASCII 列
void paintHexWatermark(QPainter& painter, const QRectF& area)
{
    QFont mono(QStringLiteral("Consolas"));
    mono.setPixelSize(11);
    painter.setFont(mono);

    const int lineHeight = 15;
    const qreal byteWidth = 24.0;
    const qreal asciiLeft = area.left() + 18 + 76 + 16 * byteWidth + 14;

    quint32 seed = 0x5EED1234u;
    auto nextByte = [&seed]() {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<quint8>((seed >> 15) & 0xFF);
    };

    int line = 0;
    for (qreal y = area.top(); y < area.bottom(); y += lineHeight, ++line) {
        const QString address =
            QStringLiteral("%1").arg(0x7FF00000u + static_cast<quint32>(line) * 16, 8, 16,
                                     QLatin1Char('0')).toUpper();
        painter.setPen(QColor(0x24, 0x39, 0x4F, 150));
        painter.drawText(QPointF(area.left() + 18, y + 11), address);

        QString ascii;
        for (int i = 0; i < 16; ++i) {
            const quint8 value = nextByte();
            const QString text = QStringLiteral("%1").arg(value, 2, 16, QLatin1Char('0')).toUpper();
            painter.setPen(value == 0x00 ? QColor(0x1B, 0x27, 0x33, 170)
                                         : QColor(0x2F, 0x54, 0x7A, 150));
            painter.drawText(QPointF(area.left() + 18 + 76 + i * byteWidth, y + 11), text);
            ascii.append((value >= 0x20 && value < 0x7F) ? QChar(value) : QLatin1Char('.'));
        }
        painter.setPen(QColor(0x25, 0x3F, 0x36, 130));
        painter.drawText(QPointF(asciiLeft, y + 11), ascii);
    }
}

QPixmap buildSplashPixmap()
{
    QPixmap pixmap(kSplashWidth, kSplashHeight);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    QPainterPath card;
    card.addRoundedRect(QRectF(0.5, 0.5, kSplashWidth - 1, kSplashHeight - 1), 14, 14);

    QLinearGradient background(0, 0, kSplashWidth, kSplashHeight);
    background.setColorAt(0.0, QColor(0x0A, 0x0F, 0x16));
    background.setColorAt(1.0, QColor(0x10, 0x18, 0x22));
    painter.fillPath(card, background);

    // 十六进制水印限制在卡片内
    painter.save();
    painter.setClipPath(card);
    paintHexWatermark(painter, QRectF(0, 0, kSplashWidth, kSplashHeight));

    // 中央压暗，保证 Logo 与标题干净可读
    QRadialGradient focus(kSplashWidth / 2.0, 150, 300);
    focus.setColorAt(0.0, QColor(0x08, 0x0D, 0x14, 235));
    focus.setColorAt(0.55, QColor(0x08, 0x0D, 0x14, 170));
    focus.setColorAt(1.0, QColor(0x08, 0x0D, 0x14, 40));
    painter.fillRect(QRectF(0, 0, kSplashWidth, kSplashHeight), focus);

    // 底部压暗，保证加载文案与版权在十六进制行上依然清晰
    QLinearGradient footer(0, kSplashHeight - 110, 0, kSplashHeight);
    footer.setColorAt(0.0, QColor(0x08, 0x0D, 0x14, 0));
    footer.setColorAt(0.5, QColor(0x08, 0x0D, 0x14, 210));
    footer.setColorAt(1.0, QColor(0x08, 0x0D, 0x14, 245));
    painter.fillRect(QRectF(0, kSplashHeight - 110, kSplashWidth, 110), footer);
    painter.restore();

    painter.setPen(QPen(QColor(0x21, 0x2E, 0x3D), 1));
    painter.drawPath(card);

    // 顶部一条极细的青蓝高光
    painter.save();
    painter.setClipPath(card);
    QLinearGradient accent(0, 0, kSplashWidth, 0);
    accent.setColorAt(0.0, QColor(0x25, 0x63, 0xEB, 0));
    accent.setColorAt(0.5, QColor(0x06, 0xB6, 0xD4, 220));
    accent.setColorAt(1.0, QColor(0x25, 0x63, 0xEB, 0));
    painter.fillRect(QRectF(0, 0, kSplashWidth, 2), accent);
    painter.restore();

    // 居中 Logo
    const QIcon icon(QStringLiteral(":/icon.ico"));
    const int logoSize = 96;
    const int logoTop = 58;
    if (!icon.isNull()) {
        const QPixmap logo = icon.pixmap(QSize(logoSize, logoSize), pixmap.devicePixelRatio());
        if (!logo.isNull()) {
            painter.drawPixmap((kSplashWidth - logoSize) / 2, logoTop,
                               logo.scaled(logoSize, logoSize, Qt::KeepAspectRatio,
                                           Qt::SmoothTransformation));
        }
    }

    // 产品名
    QFont titleFont = Sn::Theme::applicationFont();
    titleFont.setPixelSize(38);
    titleFont.setWeight(QFont::DemiBold);
    painter.setFont(titleFont);
    painter.setPen(QColor(0xF2, 0xF6, 0xFA));
    painter.drawText(QRect(0, logoTop + logoSize + 14, kSplashWidth, 48),
                     Qt::AlignHCenter | Qt::AlignVCenter, QStringLiteral("SudoNative"));

    // 版本
    QFont versionFont = Sn::Theme::applicationFont();
    versionFont.setPixelSize(14);
    painter.setFont(versionFont);
    painter.setPen(QColor(0x38, 0xBD, 0xF8));
    painter.drawText(QRect(0, logoTop + logoSize + 62, kSplashWidth, 24),
                     Qt::AlignHCenter | Qt::AlignVCenter,
                     QStringLiteral(SN_VERSION_STRING));

    // 左下原来那行固定的“正在加载功能模块…”删掉：启动页现在显示真实步骤清单
    // 右下版权
    painter.setPen(QColor(0x5C, 0x6C, 0x7E));
    painter.drawText(QRect(kSplashWidth - 320, kSplashHeight - 40, 296, 20),
                     Qt::AlignRight | Qt::AlignVCenter,
                     QStringLiteral("(C) 2026-2027 Creative Gears"));

    painter.end();

    // 调试钩子：设 SN_SPLASH_DUMP=<路径> 时把启动页写成 PNG，便于离线检查版式
    const QString dumpPath = qEnvironmentVariable("SN_SPLASH_DUMP");
    if (!dumpPath.isEmpty())
        pixmap.save(dumpPath, "PNG");

    return pixmap;
}

} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);

    Sn::AppSettings::initialize();
    app.setApplicationDisplayName(QStringLiteral("SudoNative"));
    app.setWindowIcon(QIcon(QStringLiteral(":/icon.ico")));
    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    app.setFont(Sn::Theme::applicationFont());
    Sn::Language::setCurrent(Sn::AppSettings::uiLanguage() == 1 ? Sn::Language::Ui::English
                                                                : Sn::Language::Ui::Chinese);
    Sn::Theme::setDarkMode(Sn::AppSettings::darkMode());
    app.setStyleSheet(Sn::Theme::globalStyleSheet(Sn::AppSettings::opacityPercent(),
                                                   Sn::AppSettings::scalePercent()));

    qRegisterMetaType<QVector<Sn::ProcessSample>>("QVector<Sn::ProcessSample>");
    qRegisterMetaType<Sn::SystemSample>("Sn::SystemSample");

    // ---------------- 单实例锁（QLocalServer） ----------------
    const QString serverName = QStringLiteral("SudoNative.SingleInstance.v1");
    {
        QLocalSocket probe;
        probe.connectToServer(serverName);
        if (probe.waitForConnected(300)) {
            probe.write("activate");
            probe.flush();
            probe.waitForBytesWritten(500);
            probe.disconnectFromServer();
            return 0;
        }
    }

    QLocalServer::removeServer(serverName);
    QLocalServer server;
    const bool serverReady = server.listen(serverName);

    // ---------------- 首次启动使用警告 ----------------
    // 离线截图/自检钩子：设了 SN_SPLASH_DUMP 或 SN_STARTUP_AUTO 时按默认选项直接放行，
    // 不然启动向导会一直等人点，启动页根本走不到出图那一步。
    const QString splashDump = qEnvironmentVariable("SN_SPLASH_DUMP");
    const bool autoStart = !splashDump.isEmpty() || qEnvironmentVariableIsSet("SN_STARTUP_AUTO");

    if (!Sn::AppSettings::warningAccepted()) {
        if (autoStart) {
            // 自检跑不动交互，先当作已接受，但不落盘（下次真人启动还会问）
        } else {
            bool accepted = false;
            if (!Sn::Dialogs::showUsageWarning(nullptr, &accepted))
                return 0;
            if (!accepted)
                return 0;
            Sn::AppSettings::setWarningAccepted(true);
        }
    }

    // ---------------- 启动菜单（分辨率 / 模式选择，先出来） ----------------
    Sn::StartupDialog startup(Sn::queryPrivilegeStatus().isElevated);
    Sn::Language::applyTo(&startup);
    if (autoStart) {
        startup.accept();
    } else {
        const int dialogResult = startup.exec();
        if (dialogResult != QDialog::Accepted)
            return 0;
    }

    // ---------------- 启动页：按真实阶段推进 ----------------
    // 每个步骤都对应一段真做的工作，不再只是一个 700ms 的空转等待
    QElapsedTimer startupClock;
    startupClock.start();

    Sn::SplashView splash(buildSplashPixmap());
    splash.setSteps({
        QStringLiteral("读取配置"),
        QStringLiteral("应用主题与语言"),
        QStringLiteral("检测权限与内核组件"),
        QStringLiteral("构建主窗口与页面"),
        QStringLiteral("采集首帧进程快照"),
        QStringLiteral("就绪"),
    });
    splash.show();
    app.processEvents();

    // 1. 读取配置：启动向导的选择落盘，个性化外观在窗口构建后统一套用
    splash.enterStep(0);
    Sn::AppSettings::setScalePercent(startup.scalePercent());
    Sn::AppSettings::setWindowPreset(startup.windowPreset());
    Sn::AppSettings::setDarkMode(startup.darkMode());
    Sn::AppSettings::setStartupFullMode(startup.fullMode());
    app.processEvents();

    // 2. 应用主题与语言
    splash.enterStep(1);
    Sn::Theme::setDarkMode(startup.darkMode());
    app.setStyleSheet(Sn::Theme::globalStyleSheet(Sn::AppSettings::opacityPercent(),
                                                  Sn::AppSettings::scalePercent()));
    app.processEvents();

    // 3. 检测权限与内核组件（真去查令牌与驱动服务状态）
    splash.enterStep(2);
    {
        const Sn::PrivilegeStatus privilege = Sn::queryPrivilegeStatus();
        const Sn::KernelStatus kernel = Sn::queryKernelStatus();
        QStringList bits;
        bits << (privilege.isElevated ? QStringLiteral("管理员会话")
                                      : QStringLiteral("普通权限会话"));
        bits << (kernel.serviceRunning ? QStringLiteral("驱动运行中")
                                       : (kernel.serviceExists ? QStringLiteral("驱动已注册未运行")
                                                               : QStringLiteral("驱动未部署")));
        bits << (kernel.testSigning ? QStringLiteral("测试签名开")
                                    : QStringLiteral("测试签名关"));
        splash.setNote(bits.join(QStringLiteral(" · ")));
    }
    app.processEvents();

    // 4. 构建主窗口与页面（构造过程会回报百分比）
    splash.enterStep(3);
    const auto onBuildProgress = [&splash](const QString& step, int percent) {
        splash.setNote(QStringLiteral("%1 · %2%").arg(step).arg(percent));
        QCoreApplication::processEvents();
    };

    const bool startFull = startup.fullMode();
    Sn::MainWindow window(startFull, nullptr, onBuildProgress);
    app.processEvents();

    if (serverReady) {
        QObject::connect(&server, &QLocalServer::newConnection, &window, [&server, &window]() {
            while (QLocalSocket* connection = server.nextPendingConnection()) {
                connection->disconnectFromServer();
                connection->deleteLater();
            }
            window.activateFromOtherInstance();
        });
    }

    // 5. 采集首帧进程快照：采样器是独立线程，等它送到为止（上限 1.5 秒，超时也照常进界面）
    splash.enterStep(4);
    QString snapshotNote;
    {
        QElapsedTimer wait;
        wait.start();
        while (!window.hasFirstSnapshot() && wait.elapsed() < 1500) {
            app.processEvents();
            QThread::msleep(15);
        }
        snapshotNote = window.hasFirstSnapshot()
                           ? QStringLiteral("已枚举 %1 个进程").arg(window.processCount())
                           : QStringLiteral("首帧仍在采样，界面先出来（不阻塞）");
        splash.setNote(snapshotNote);
    }

    // 6. 就绪：所有步骤完成，最后一行写「进程数 + 启动耗时」
    splash.enterStep(5,
                     QStringLiteral("%1 · 启动耗时 %2 ms")
                         .arg(snapshotNote)
                         .arg(QString::number(startupClock.elapsed())));
    app.processEvents();
    splash.completeAll();
    app.processEvents();

    const QString dumpPath = qEnvironmentVariable("SN_SPLASH_DUMP");
    if (!dumpPath.isEmpty())
        splash.grab().save(dumpPath, "PNG");

    // 主界面已经出来，再让启动页退场，避免中间出现空白帧
    window.show();
    Sn::Glass::applyBackdrop(&window);
    app.processEvents();
    splash.close();
    // 自检模式只为了把启动页抓成图，主界面起来就退出，别留下来占单实例锁
    if (autoStart)
        return 0;

    return app.exec();
}
