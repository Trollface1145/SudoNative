#include "UI/HexEditView.h"

#include <QFontDatabase>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QWheelEvent>

#include "UI/Theme.h"

namespace Sn {

namespace {

QColor pendingColor()
{
    // 暗色下用亮黄，亮色下用深琥珀，保证两种主题都读得清
    return Theme::isDarkMode() ? QColor(0xF5, 0xD0, 0x42) : QColor(0xB4, 0x53, 0x09);
}

} // namespace

HexEditView::HexEditView(QWidget* parent)
    : QAbstractScrollArea(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setFrameShape(QFrame::NoFrame);
    viewport()->setAutoFillBackground(false);

    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setFamily(QStringLiteral("Consolas"));
    mono.setStyleHint(QFont::Monospace);
    mono.setPointSizeF(mono.pointSizeF() + 0.5);
    setFont(mono);

    metricsChanged();
}

void HexEditView::metricsChanged()
{
    const QFontMetrics fm(font());
    m_charWidth = fm.horizontalAdvance(QLatin1Char('0'));
    if (m_charWidth <= 0)
        m_charWidth = 8;
    m_rowHeight = fm.height() + 6;
    m_offsetWidth = m_charWidth * 12 + m_charWidth;   // 12 位偏移 + 间隔
    m_cellWidth = m_charWidth * 3;                    // 两位十六进制 + 间隔
    m_asciiWidth = m_charWidth;
    updateScrollBars();
}

void HexEditView::setData(const QByteArray& data, quint64 baseAddress)
{
    m_data = data;
    m_base = baseAddress;
    m_pending.clear();
    m_cursor = 0;
    m_highNibblePending = false;
    updateScrollBars();
    viewport()->update();
    emit pendingChanged(0);
}

void HexEditView::acceptSavedData(const QByteArray& data)
{
    m_data = data;
    m_pending.clear();
    m_highNibblePending = false;
    if (m_cursor >= m_data.size())
        m_cursor = qMax(0, m_data.size() - 1);
    updateScrollBars();
    viewport()->update();
    emit pendingChanged(0);
}

QVector<QPair<int, unsigned char>> HexEditView::pendingBytes() const
{
    QVector<QPair<int, unsigned char>> list;
    list.reserve(m_pending.size());
    QList<int> keys = m_pending.keys();
    std::sort(keys.begin(), keys.end());
    for (int key : keys)
        list.append({ key, m_pending.value(key) });
    return list;
}

void HexEditView::revertByte(int index)
{
    if (!m_pending.contains(index))
        return;
    m_pending.remove(index);
    viewport()->update();
    emit pendingChanged(m_pending.size());
}

void HexEditView::revertAll()
{
    if (m_pending.isEmpty())
        return;
    m_pending.clear();
    m_highNibblePending = false;
    viewport()->update();
    emit pendingChanged(0);
}

void HexEditView::selectByte(int index)
{
    setCursorIndex(index);
}

void HexEditView::markPending(int index, unsigned char value)
{
    if (index < 0 || index >= m_data.size())
        return;
    if (value == static_cast<unsigned char>(m_data.at(index)))
        m_pending.remove(index);
    else
        m_pending.insert(index, value);
    viewport()->update();
    emit pendingChanged(m_pending.size());
}

void HexEditView::setCursorIndex(int index)
{
    if (m_data.isEmpty())
        return;
    m_cursor = qBound(0, index, m_data.size() - 1);
    m_highNibblePending = false;
    ensureCursorVisible();
    viewport()->update();
}

void HexEditView::updateScrollBars()
{
    const int rows = (m_data.size() + kBytesPerRow - 1) / kBytesPerRow;
    const int contentHeight = rows * m_rowHeight;
    const int contentWidth = m_offsetWidth + kBytesPerRow * m_cellWidth + m_charWidth * 2
                             + kBytesPerRow * m_asciiWidth + m_charWidth * 4;

    verticalScrollBar()->setRange(0, qMax(0, contentHeight - viewport()->height()));
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(m_rowHeight);

    horizontalScrollBar()->setRange(0, qMax(0, contentWidth - viewport()->width()));
    horizontalScrollBar()->setPageStep(viewport()->width());
    horizontalScrollBar()->setSingleStep(m_charWidth);
}

void HexEditView::resizeEvent(QResizeEvent* event)
{
    QAbstractScrollArea::resizeEvent(event);
    metricsChanged();
}

bool HexEditView::rowVisible(int row) const
{
    const int top = verticalScrollBar()->value();
    const int y = row * m_rowHeight - top;
    return y + m_rowHeight > 0 && y < viewport()->height();
}

void HexEditView::ensureCursorVisible()
{
    if (m_data.isEmpty())
        return;
    const int row = m_cursor / kBytesPerRow;
    const int top = verticalScrollBar()->value();
    const int y = row * m_rowHeight;
    if (y < top) {
        verticalScrollBar()->setValue(y);
    } else if (y + m_rowHeight > top + viewport()->height()) {
        verticalScrollBar()->setValue(y + m_rowHeight - viewport()->height());
    }
}

QRect HexEditView::byteRect(int index) const
{
    const int row = index / kBytesPerRow;
    const int column = index % kBytesPerRow;
    const int x = m_offsetWidth + column * m_cellWidth - horizontalScrollBar()->value();
    const int y = row * m_rowHeight - verticalScrollBar()->value();
    return QRect(x, y, m_cellWidth, m_rowHeight);
}

QRect HexEditView::asciiRect(int index) const
{
    const int row = index / kBytesPerRow;
    const int column = index % kBytesPerRow;
    const int x = m_offsetWidth + kBytesPerRow * m_cellWidth + m_charWidth * 2
                  + column * m_asciiWidth - horizontalScrollBar()->value();
    const int y = row * m_rowHeight - verticalScrollBar()->value();
    return QRect(x, y, m_asciiWidth, m_rowHeight);
}

int HexEditView::byteAt(const QPoint& pos) const
{
    if (m_data.isEmpty())
        return -1;

    const int top = verticalScrollBar()->value();
    const int row = (pos.y() + top) / m_rowHeight;
    if (row < 0)
        return -1;

    const int localX = pos.x() + horizontalScrollBar()->value();
    if (localX >= m_offsetWidth - m_charWidth) {
        const int asciiStart = m_offsetWidth + kBytesPerRow * m_cellWidth + m_charWidth;
        if (localX >= asciiStart) {
            const int column = (localX - asciiStart) / m_asciiWidth;
            const int index = row * kBytesPerRow + qBound(0, column, kBytesPerRow - 1);
            return index < m_data.size() ? index : -1;
        }
        const int column = (localX - m_offsetWidth) / m_cellWidth;
        if (column < 0 || column >= kBytesPerRow)
            return -1;
        const int index = row * kBytesPerRow + column;
        return index < m_data.size() ? index : -1;
    }
    return -1;
}

void HexEditView::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    QPainter painter(viewport());
    painter.fillRect(viewport()->rect(), Theme::isDarkMode() ? QColor(0x0F, 0x17, 0x2A)
                                                            : QColor(0xFF, 0xFF, 0xFF));
    painter.setFont(font());

    if (m_data.isEmpty()) {
        painter.setPen(Theme::textSecondary());
        painter.drawText(viewport()->rect().adjusted(10, 10, -10, -10), Qt::AlignTop | Qt::AlignLeft,
                         QStringLiteral("没有数据：先打开文件，或在上方选择内存区域。"));
        return;
    }

    const QFontMetrics fm(font());
    const int top = verticalScrollBar()->value();
    const int firstRow = qMax(0, top / m_rowHeight);
    const int lastRow = qMin((m_data.size() + kBytesPerRow - 1) / kBytesPerRow - 1,
                             (top + viewport()->height()) / m_rowHeight + 1);

    const QColor normalText = Theme::textPrimary();
    const QColor offsetText = Theme::textSecondary();
    const QColor asciiText = Theme::isDarkMode() ? QColor(0x7D, 0xD3, 0xFC) : QColor(0x03, 0x69, 0xA1);
    const QColor pendingText = pendingColor();
    const QColor cursorBackdrop = Theme::isDarkMode() ? QColor(0x25, 0x63, 0xEB, 0x66)
                                                      : QColor(0x25, 0x63, 0xEB, 0x33);

    for (int row = firstRow; row <= lastRow; ++row) {
        const int rowIndex = row * kBytesPerRow;
        const int y = row * m_rowHeight - top;

        // 偏移
        const QString offsetLabel = QStringLiteral("%1").arg(m_base + static_cast<quint64>(rowIndex), 12, 16,
                                                             QLatin1Char('0')).toUpper();
        painter.setPen(offsetText);
        painter.drawText(QRect(0, y, m_offsetWidth - m_charWidth, m_rowHeight),
                         Qt::AlignVCenter | Qt::AlignLeft, offsetLabel);

        for (int column = 0; column < kBytesPerRow; ++column) {
            const int index = rowIndex + column;
            if (index >= m_data.size())
                break;

            const int x = m_offsetWidth + column * m_cellWidth - horizontalScrollBar()->value();
            const bool pending = m_pending.contains(index);
            const unsigned char value = pending ? m_pending.value(index)
                                                : static_cast<unsigned char>(m_data.at(index));

            if (index == m_cursor && m_mode == Mode::Hex) {
                const QRect highlight(x - 1, y + 1, m_cellWidth + 2, m_rowHeight - 2);
                painter.fillRect(highlight, cursorBackdrop);
                painter.setPen(Theme::accentStart());
                painter.drawRect(highlight.adjusted(0, 0, -1, -1));
            }

            painter.setPen(pending ? pendingText : normalText);
            QFont byteFont = font();
            byteFont.setBold(pending);
            painter.setFont(byteFont);
            painter.drawText(QRect(x, y, m_cellWidth, m_rowHeight), Qt::AlignVCenter | Qt::AlignLeft,
                             QStringLiteral("%1").arg(value, 2, 16, QLatin1Char('0')).toUpper());
            painter.setFont(font());
        }

        // ASCII
        for (int column = 0; column < kBytesPerRow; ++column) {
            const int index = rowIndex + column;
            if (index >= m_data.size())
                break;
            const int x = m_offsetWidth + kBytesPerRow * m_cellWidth + m_charWidth * 2
                          + column * m_asciiWidth - horizontalScrollBar()->value();
            const bool pending = m_pending.contains(index);
            const unsigned char value = pending ? m_pending.value(index)
                                                : static_cast<unsigned char>(m_data.at(index));

            if (index == m_cursor && m_mode == Mode::Ascii) {
                const QRect highlight(x, y + 1, m_asciiWidth, m_rowHeight - 2);
                painter.fillRect(highlight, cursorBackdrop);
            }

            const QChar shown = (value >= 0x20 && value < 0x7F) ? QChar(value) : QLatin1Char('.');
            painter.setPen(pending ? pendingText : asciiText);
            painter.drawText(QRect(x, y, m_asciiWidth, m_rowHeight), Qt::AlignVCenter | Qt::AlignLeft,
                             QString(shown));
        }
    }

    Q_UNUSED(fm);
}

void HexEditView::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) {
        QAbstractScrollArea::mousePressEvent(event);
        return;
    }

    const int index = byteAt(event->pos());
    if (index < 0)
        return;

    const int localX = event->pos().x() + horizontalScrollBar()->value();
    const int asciiStart = m_offsetWidth + kBytesPerRow * m_cellWidth + m_charWidth;
    m_mode = localX >= asciiStart ? Mode::Ascii : Mode::Hex;
    setCursorIndex(index);
    setFocus(Qt::MouseFocusReason);
}

void HexEditView::mouseDoubleClickEvent(QMouseEvent* event)
{
    mousePressEvent(event);
}

void HexEditView::applyHexNibble(int value)
{
    if (m_data.isEmpty())
        return;

    const unsigned char original = m_pending.contains(m_cursor) ? m_pending.value(m_cursor)
                                                                : static_cast<unsigned char>(m_data.at(m_cursor));
    unsigned char updated = original;
    if (!m_highNibblePending) {
        m_highNibble = value;
        m_highNibblePending = true;
        updated = static_cast<unsigned char>((value << 4) | (original & 0x0F));
    } else {
        updated = static_cast<unsigned char>((m_highNibble << 4) | (value & 0x0F));
        m_highNibblePending = false;
    }

    if (updated == static_cast<unsigned char>(m_data.at(m_cursor)))
        m_pending.remove(m_cursor);
    else
        m_pending.insert(m_cursor, updated);

    viewport()->update();
    emit pendingChanged(m_pending.size());
    emit byteChanged(m_cursor);

    if (!m_highNibblePending)
        setCursorIndex(m_cursor + 1);
}

void HexEditView::keyPressEvent(QKeyEvent* event)
{
    if (m_data.isEmpty()) {
        QAbstractScrollArea::keyPressEvent(event);
        return;
    }

    const int rowsPerPage = qMax(1, viewport()->height() / m_rowHeight);

    switch (event->key()) {
    case Qt::Key_Left:
        setCursorIndex(m_cursor - 1);
        return;
    case Qt::Key_Right:
        setCursorIndex(m_cursor + 1);
        return;
    case Qt::Key_Up:
        setCursorIndex(m_cursor - kBytesPerRow);
        return;
    case Qt::Key_Down:
        setCursorIndex(m_cursor + kBytesPerRow);
        return;
    case Qt::Key_PageUp:
        setCursorIndex(m_cursor - kBytesPerRow * rowsPerPage);
        return;
    case Qt::Key_PageDown:
        setCursorIndex(m_cursor + kBytesPerRow * rowsPerPage);
        return;
    case Qt::Key_Home:
        setCursorIndex(m_cursor - (m_cursor % kBytesPerRow));
        return;
    case Qt::Key_End:
        setCursorIndex(m_cursor - (m_cursor % kBytesPerRow) + kBytesPerRow - 1);
        return;
    case Qt::Key_Tab:
        m_mode = (m_mode == Mode::Hex) ? Mode::Ascii : Mode::Hex;
        m_highNibblePending = false;
        viewport()->update();
        return;
    case Qt::Key_Escape:
        revertByte(m_cursor);
        return;
    default:
        break;
    }

    const QString text = event->text();
    if (text.isEmpty()) {
        QAbstractScrollArea::keyPressEvent(event);
        return;
    }

    const QChar ch = text.at(0);
    if (m_mode == Mode::Hex) {
        const int digit = QString(QStringLiteral("0123456789ABCDEF")).indexOf(ch.toUpper());
        if (digit >= 0) {
            applyHexNibble(digit);
            return;
        }
    } else if (ch.isPrint() && ch.unicode() >= 0x20 && ch.unicode() < 0x7F) {
        const unsigned char value = static_cast<unsigned char>(ch.unicode());
        if (value == static_cast<unsigned char>(m_data.at(m_cursor)))
            m_pending.remove(m_cursor);
        else
            m_pending.insert(m_cursor, value);
        viewport()->update();
        emit pendingChanged(m_pending.size());
        emit byteChanged(m_cursor);
        setCursorIndex(m_cursor + 1);
        return;
    }

    QAbstractScrollArea::keyPressEvent(event);
}

void HexEditView::wheelEvent(QWheelEvent* event)
{
    if (event->modifiers() & Qt::ControlModifier) {
        // Ctrl + 滚轮缩放字体
        QFont adjusted = font();
        const int delta = event->angleDelta().y() > 0 ? 1 : -1;
        const qreal size = qBound(6.0, adjusted.pointSizeF() + delta * 0.5, 22.0);
        adjusted.setPointSizeF(size);
        setFont(adjusted);
        metricsChanged();
        viewport()->update();
        event->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(event);
}

QString HexEditView::textDump() const
{
    QStringList lines;
    for (int offset = 0; offset < m_data.size(); offset += kBytesPerRow) {
        const int count = qMin(kBytesPerRow, m_data.size() - offset);
        QString hex;
        QString ascii;
        for (int i = 0; i < count; ++i) {
            const unsigned char byte = static_cast<unsigned char>(m_data.at(offset + i));
            hex += QStringLiteral("%1 ").arg(byte, 2, 16, QLatin1Char('0')).toUpper();
            ascii += (byte >= 0x20 && byte < 0x7F) ? QLatin1Char(static_cast<char>(byte)) : QLatin1Char('.');
        }
        while (hex.size() < kBytesPerRow * 3)
            hex += QLatin1Char(' ');
        lines << QStringLiteral("%1  %2 %3")
                     .arg(m_base + static_cast<quint64>(offset), 12, 16, QLatin1Char('0'))
                     .arg(hex, ascii);
    }
    return lines.join(QLatin1Char('\n'));
}

} // namespace Sn
