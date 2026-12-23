#include "qrcode.h"

#include <QPainter>

#include <qrencode.h>

QrCode::QrCode(QQuickItem *parent) : QQuickPaintedItem(parent) { setAntialiasing(false); }

void QrCode::setText(const QString &text) {
    if (text == m_text)
        return;
    m_text = text;
    m_cells.clear();
    m_width = 0;
    if (!text.isEmpty()) {
        if (QRcode *code = QRcode_encodeString(text.toUtf8().constData(), 0, QR_ECLEVEL_L, QR_MODE_8, 1)) {
            m_width = code->width;
            m_cells.resize(m_width * m_width);
            for (int i = 0; i < m_width * m_width; ++i)
                m_cells[i] = code->data[i] & 1;
            QRcode_free(code);
        }
    }
    emit textChanged();
    update();
}

void QrCode::setDark(const QColor &c) {
    if (c == m_dark)
        return;
    m_dark = c;
    emit colorsChanged();
    update();
}

void QrCode::setLight(const QColor &c) {
    if (c == m_light)
        return;
    m_light = c;
    emit colorsChanged();
    update();
}

void QrCode::paint(QPainter *painter) {
    painter->fillRect(boundingRect(), m_light);
    if (m_width == 0)
        return;
    // A quiet zone of two modules all round, whole pixels per module so the
    // code stays sharp.
    const int total = m_width + 4;
    const int cell = qMax(1, int(qMin(width(), height())) / total);
    const int offset = (int(qMin(width(), height())) - cell * total) / 2 + 2 * cell;
    for (int y = 0; y < m_width; ++y)
        for (int x = 0; x < m_width; ++x)
            if (m_cells[y * m_width + x])
                painter->fillRect(offset + x * cell, offset + y * cell, cell, cell, m_dark);
}
