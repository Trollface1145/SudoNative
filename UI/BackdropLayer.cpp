#include "UI/BackdropLayer.h"

#include <QFileInfo>
#include <QImageReader>
#include <QMovie>
#include <QPainter>
#include <QPixmap>
#include <QTimer>
#include <QDateTime>

#include "UI/Theme.h"

namespace Sn {

namespace {

// 廉价但够看的柔化：先缩到小图再放大回来，两次叠加去掉阶梯感。
// 半径越大缩得越小；比逐像素卷积快几个数量级，滚动重绘也不掉帧。
QImage soften(const QImage& source, int radius)
{
    if (source.isNull() || radius <= 0)
        return source;
    const int factor = qBound(2, 1 + radius / 2, 12);
    const QSize smallSize(qMax(1, source.width() / factor), qMax(1, source.height() / factor));
    QImage blurred = source.scaled(smallSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                         .scaled(source.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const int second = qMax(1, factor / 2);
    blurred = blurred.scaled(qMax(1, source.width() / second), qMax(1, source.height() / second),
                             Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                  .scaled(source.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return blurred;
}

QString configKey(const BackdropConfig& config, int frame, const QSize& size)
{
    return QStringLiteral("%1|%2|%3|%4|%5|%6|%7x%8|%9")
        .arg(config.path)
        .arg(static_cast<int>(config.fit))
        .arg(config.blur)
        .arg(config.opacity)
        .arg(config.scrimColor)
        .arg(config.scrimStrength)
        .arg(size.width())
        .arg(size.height())
        .arg(frame);
}

} // namespace

// ---------------------------------------------------------------------------
// BackdropLayer
// ---------------------------------------------------------------------------

BackdropLayer::BackdropLayer(QWidget* parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setFocusPolicy(Qt::NoFocus);
    setObjectName(QStringLiteral("BackdropLayer"));

    m_watch = new QTimer(this);
    m_watch->setInterval(1500);
    connect(m_watch, &QTimer::timeout, this, [this]() {
        if (m_config.path.isEmpty())
            return;
        const QFileInfo info(m_config.path);
        if (!info.exists()) {
            m_source = QImage();
            m_loadedPath.clear();
            invalidate();
            return;
        }
        // 换了图但文件名不变时也要能刷新
        const QString stamp = QStringLiteral("%1|%2")
                                  .arg(info.lastModified().toMSecsSinceEpoch())
                                  .arg(info.size());
        if (stamp != m_loadedPath) {
            m_loadedPath = stamp;
            setConfig(m_config);
        }
    });
    m_watch->start();
}

QImage BackdropLayer::loadSource(const QString& path)
{
    if (path.isEmpty())
        return QImage();
    QImageReader reader(path);
    reader.setAutoTransform(true);
    QImage image = reader.read();
    return image;
}

void BackdropLayer::ensureMovie()
{
    if (m_movie) {
        m_movie->stop();
        m_movie->deleteLater();
        m_movie = nullptr;
    }
    if (m_config.path.isEmpty() || !m_config.path.endsWith(QStringLiteral(".gif"), Qt::CaseInsensitive))
        return;
    auto* movie = new QMovie(m_config.path, QByteArray(), this);
    if (!movie->isValid() || movie->frameCount() <= 1) {
        movie->deleteLater();
        return;   // 单帧 gif 当静态图处理
    }
    m_movie = movie;
    connect(m_movie, &QMovie::frameChanged, this, [this]() { invalidate(); });
    m_movie->start();
}

void BackdropLayer::setConfig(const BackdropConfig& config)
{
    m_config = config;
    const QFileInfo info(config.path);
    m_loadedPath = info.exists()
                       ? QStringLiteral("%1|%2").arg(info.lastModified().toMSecsSinceEpoch()).arg(info.size())
                       : QString();
    m_source = loadSource(config.path);
    ensureMovie();
    setVisible(config.enabled && (!m_source.isNull() || m_movie));
    invalidate();
}

void BackdropLayer::invalidate()
{
    m_cacheKey.clear();
    update();
}

void BackdropLayer::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    invalidate();
}

QImage BackdropLayer::compose(const BackdropConfig& config, const QSize& target, const QImage& source)
{
    QImage canvas(target, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Theme::background());

    if (!source.isNull() && target.width() > 0 && target.height() > 0) {
        QPainter painter(&canvas);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        const QRect area(QPoint(0, 0), target);

        switch (config.fit) {
        case BackdropFit::Fill: {
            const QImage scaled = source.scaled(target, Qt::KeepAspectRatioByExpanding,
                                                Qt::SmoothTransformation);
            const QPoint offset((target.width() - scaled.width()) / 2,
                                (target.height() - scaled.height()) / 2);
            painter.drawImage(offset, scaled);
            break;
        }
        case BackdropFit::Fit: {
            const QImage scaled = source.scaled(target, Qt::KeepAspectRatio,
                                                Qt::SmoothTransformation);
            painter.drawImage(QPoint((target.width() - scaled.width()) / 2,
                                     (target.height() - scaled.height()) / 2),
                              scaled);
            break;
        }
        case BackdropFit::Stretch:
            painter.drawImage(area, source.scaled(target, Qt::IgnoreAspectRatio,
                                                  Qt::SmoothTransformation));
            break;
        case BackdropFit::Tile:
            painter.drawTiledPixmap(area, QPixmap::fromImage(source));
            break;
        case BackdropFit::Center: {
            const QPoint offset((target.width() - source.width()) / 2,
                                (target.height() - source.height()) / 2);
            painter.drawImage(offset, source);
            break;
        }
        }
    }

    if (config.blur > 0)
        canvas = soften(canvas, config.blur);

    if (config.scrimStrength > 0) {
        QColor scrim = Personalization::maskColor(config.scrimColor, Theme::accentStart());
        scrim.setAlpha(qBound(0, config.scrimStrength * 255 / 100, 255));
        QPainter painter(&canvas);
        painter.fillRect(canvas.rect(), scrim);
    }
    return canvas;
}

void BackdropLayer::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    if (!isVisible() || width() <= 0 || height() <= 0)
        return;

    const int frame = m_movie ? m_movie->currentFrameNumber() : -1;
    const QString key = configKey(m_config, frame, size());
    if (key != m_cacheKey) {
        QImage source = m_source;
        if (m_movie)
            source = m_movie->currentImage();
        m_cache = compose(m_config, size(), source);
        m_cacheKey = key;
    }

    QPainter painter(this);
    painter.setOpacity(qBound(10, m_config.opacity, 100) / 100.0);
    painter.drawImage(0, 0, m_cache);
}

// ---------------------------------------------------------------------------
// DimMask
// ---------------------------------------------------------------------------

DimMask::DimMask(QWidget* parent)
    : QWidget(parent)
{
    // 蒙板只负责压亮度：不吃鼠标、不抢焦点，点得到下面的每一个控件
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setFocusPolicy(Qt::NoFocus);
    setObjectName(QStringLiteral("DimMask"));
}

void DimMask::setConfig(const WindowMaskConfig& config)
{
    m_config = config;
    setVisible(config.enabled && config.strength > 0);
    update();
}

void DimMask::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    if (m_config.strength <= 0)
        return;
    QColor color = Personalization::maskColor(m_config.color, Theme::accentStart());
    color.setAlpha(qBound(0, m_config.strength * 255 / 100, 255));
    QPainter painter(this);
    painter.fillRect(rect(), color);
}

} // namespace Sn
