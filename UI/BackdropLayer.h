#pragma once

#include <QImage>
#include <QWidget>

#include "Core/Personalization.h"

class QMovie;
class QTimer;

namespace Sn {

// 背景层：底图 + 填充方式 + 模糊 + 蒙板。挂在主窗口客户区最底层，不吃鼠标。
class BackdropLayer : public QWidget
{
    Q_OBJECT

public:
    explicit BackdropLayer(QWidget* parent = nullptr);

    void setConfig(const BackdropConfig& config);
    const BackdropConfig& config() const { return m_config; }
    // 供预览控件复用同一套合成逻辑（不依赖本控件尺寸）
    static QImage compose(const BackdropConfig& config, const QSize& target, const QImage& source);
    // 载入图片（含动图首帧）；失败返回空图
    static QImage loadSource(const QString& path);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void invalidate();
    void ensureMovie();

    BackdropConfig m_config;
    QImage m_source;
    QString m_loadedPath;
    QMovie* m_movie = nullptr;
    QTimer* m_watch = nullptr;      // 文件被换掉/删掉时重新读取
    QImage m_cache;
    QString m_cacheKey;
};

// 窗口蒙板：整窗一层柔光，只压亮度不改对比，鼠标事件全部穿透
class DimMask : public QWidget
{
    Q_OBJECT

public:
    explicit DimMask(QWidget* parent = nullptr);

    void setConfig(const WindowMaskConfig& config);
    const WindowMaskConfig& config() const { return m_config; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    WindowMaskConfig m_config;
};

} // namespace Sn
