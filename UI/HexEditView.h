#pragma once

#include <QAbstractScrollArea>
#include <QByteArray>
#include <QHash>
#include <QVector>

namespace Sn {

// 十六进制视图：偏移 + 16 列字节 + ASCII，直接在上面改字节。
// 改过的字节用黄色显示，保存前只存在内存里（不改目标进程）；Esc 撤销当前字节的改动。
class HexEditView : public QAbstractScrollArea
{
    Q_OBJECT

public:
    explicit HexEditView(QWidget* parent = nullptr);

    static constexpr int kBytesPerRow = 16;

    void setData(const QByteArray& data, quint64 baseAddress);
    QByteArray data() const { return m_data; }
    quint64 baseAddress() const { return m_base; }

    int pendingCount() const { return m_pending.size(); }
    QVector<QPair<int, unsigned char>> pendingBytes() const;

    // 保存成功后调用：把数据替换成从进程重读回来的内容，并清空待写入集合
    void acceptSavedData(const QByteArray& data);

    void revertByte(int index);
    void revertAll();
    void selectByte(int index);
    // 写入失败 / 回读不一致时，把没生效的字节重新标黄，免得误以为写成功了
    void markPending(int index, unsigned char value);
    QString textDump() const;

signals:
    void pendingChanged(int count);
    void byteChanged(int index);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    enum class Mode { Hex, Ascii };

    void updateScrollBars();
    void ensureCursorVisible();
    QRect byteRect(int index) const;
    QRect asciiRect(int index) const;
    int byteAt(const QPoint& pos) const;
    bool rowVisible(int row) const;
    void setCursorIndex(int index);
    void applyHexNibble(int value);
    void metricsChanged();

    QByteArray m_data;
    QHash<int, unsigned char> m_pending;
    quint64 m_base = 0;
    int m_cursor = 0;
    Mode m_mode = Mode::Hex;
    bool m_highNibblePending = false;
    int m_highNibble = 0;

    int m_rowHeight = 20;
    int m_charWidth = 8;
    int m_offsetWidth = 0;
    int m_cellWidth = 0;
    int m_asciiWidth = 0;
};

} // namespace Sn
