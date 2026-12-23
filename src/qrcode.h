#pragma once

#include <QColor>
#include <QQuickPaintedItem>
#include <QVector>

// A QR code drawn in the theme's own colors, for the phone to scan.
class QrCode : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(QString text READ text WRITE setText NOTIFY textChanged)
    Q_PROPERTY(QColor dark READ dark WRITE setDark NOTIFY colorsChanged)
    Q_PROPERTY(QColor light READ light WRITE setLight NOTIFY colorsChanged)
    Q_PROPERTY(int modules READ modules NOTIFY textChanged)

public:
    explicit QrCode(QQuickItem *parent = nullptr);

    QString text() const { return m_text; }
    void setText(const QString &text);
    QColor dark() const { return m_dark; }
    void setDark(const QColor &c);
    QColor light() const { return m_light; }
    void setLight(const QColor &c);
    int modules() const { return m_width; }

    void paint(QPainter *painter) override;

signals:
    void textChanged();
    void colorsChanged();

private:
    QString m_text;
    QColor m_dark = Qt::black;
    QColor m_light = Qt::white;
    int m_width = 0;
    QVector<bool> m_cells;
};
