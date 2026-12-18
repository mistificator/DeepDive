#include "PauseMenuOverlay.h"
#include "AppIcon.h"
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRadialGradient>
#include <QStackedWidget>
#include <QStyle>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace {

enum class KeyCategory {
    Inactive,
    Movement,
    CameraWorld,
    RenderAudio,
    System
};

QColor categoryAccent(KeyCategory cat) {
    switch (cat) {
    case KeyCategory::Movement:    return QColor(72, 224, 245);  // Cyan
    case KeyCategory::CameraWorld: return QColor(250, 198, 92);  // Warm gold
    case KeyCategory::RenderAudio: return QColor(102, 232, 178); // Seafoam
    case KeyCategory::System:      return QColor(242, 126, 126); // Soft coral
    case KeyCategory::Inactive:
    default:                       return QColor(95, 130, 150);
    }
}

void drawLeaderCallout(QPainter& p,
                       const QPointF& anchor,
                       const QPointF& elbow,
                       const QPointF& labelPos,
                       Qt::Alignment align,
                       const QString& tag,
                       const QString& desc,
                       const QColor& accent) {
    // Dark halo under leader line for clean separation over keycaps / chassis
    QPen haloPen(QColor(4, 14, 22, 210), 3.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(haloPen);
    p.drawLine(anchor, elbow);
    p.drawLine(elbow, labelPos);

    QPen linePen(QColor(accent.red(), accent.green(), accent.blue(), 205),
                 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(linePen);
    p.drawLine(anchor, elbow);
    p.drawLine(elbow, labelPos);

    // Anchor dot
    p.setBrush(accent);
    p.setPen(QPen(QColor(4, 18, 28), 1.5));
    p.drawEllipse(anchor, 3.6, 3.6);

    // Text layout
    QFont tagFont("Segoe UI", 10, QFont::Bold);
    QFont descFont("Segoe UI", 10, QFont::Normal);
    QFontMetricsF fmTag(tagFont);
    QFontMetricsF fmDesc(descFont);

    const QString sep = desc.isEmpty() ? QString() : QStringLiteral("  ");
    const qreal tagW  = fmTag.horizontalAdvance(tag);
    const qreal sepW  = fmDesc.horizontalAdvance(sep);
    const qreal descW = fmDesc.horizontalAdvance(desc);
    const qreal totalW = tagW + sepW + descW;

    qreal startX = labelPos.x();
    if (align & Qt::AlignRight) {
        startX = labelPos.x() - totalW - 8.0;
    } else if (align & Qt::AlignHCenter) {
        startX = labelPos.x() - totalW * 0.5;
    } else {
        startX = labelPos.x() + 8.0;
    }

    qreal baseY = labelPos.y() + 4.0;
    if (align & Qt::AlignTop) {
        baseY = labelPos.y() - 7.0;
    } else if (align & Qt::AlignBottom) {
        baseY = labelPos.y() + 15.0;
    }

    // Subtle dark pill behind label text
    const QRectF pillRect(startX - 6.0, baseY - 13.5, totalW + 12.0, 19.0);
    p.setPen(QPen(QColor(accent.red(), accent.green(), accent.blue(), 75), 1.0));
    p.setBrush(QColor(6, 22, 34, 215));
    p.drawRoundedRect(pillRect, 4.0, 4.0);

    p.setFont(tagFont);
    p.setPen(accent);
    p.drawText(QPointF(startX, baseY), tag);

    if (!desc.isEmpty()) {
        p.setFont(descFont);
        p.setPen(QColor(220, 242, 252));
        p.drawText(QPointF(startX + tagW + sepW, baseY), desc);
    }
}

} // namespace

class ControlsDiagramWidget : public QWidget {
public:
    explicit ControlsDiagramWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumSize(780, 380);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    void setMode(int mode) {
        m_mode = std::clamp(mode, 0, 1);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);

        constexpr qreal logicalW = 1100.0;
        constexpr qreal logicalH = 520.0;

        const qreal sx = width() / logicalW;
        const qreal sy = height() / logicalH;
        const qreal scale = std::min(sx, sy);

        const qreal ox = (width() - logicalW * scale) * 0.5;
        const qreal oy = (height() - logicalH * scale) * 0.5;

        p.save();
        p.translate(ox, oy);
        p.scale(scale, scale);

        if (m_mode == 0) {
            drawKeyboardAndMouse(p);
        } else {
            drawGamepad(p);
        }

        drawLegend(p);
        p.restore();
    }

private:
    struct KeyDef {
        QString label;
        qreal x;
        qreal y;
        qreal w;
        qreal h;
        KeyCategory cat;
    };

    void drawKey(QPainter& p, const KeyDef& k) const {
        const QRectF r(k.x, k.y, k.w, k.h);
        const QColor acc = categoryAccent(k.cat);

        if (k.cat == KeyCategory::Inactive) {
            p.setBrush(QColor(12, 30, 44, 195));
            p.setPen(QPen(QColor(68, 112, 136, 115), 1.1));
        } else {
            p.setBrush(QColor(acc.red() / 4 + 10, acc.green() / 4 + 16, acc.blue() / 4 + 22, 235));
            p.setPen(QPen(acc, 1.6));
        }
        p.drawRoundedRect(r, 5.0, 5.0);

        QFont f("Segoe UI", k.label.size() > 2 ? 8 : 9,
                k.cat == KeyCategory::Inactive ? QFont::Normal : QFont::Bold);
        p.setFont(f);
        p.setPen(k.cat == KeyCategory::Inactive ? QColor(125, 165, 185, 160) : QColor(238, 250, 255));
        p.drawText(r, Qt::AlignCenter, k.label);
    }

    void drawKeyboardAndMouse(QPainter& p) const {
        // Keyboard chassis
        const QRectF kbChassis(134.0, 124.0, 614.0, 246.0);
        p.setBrush(QColor(7, 22, 34, 230));
        p.setPen(QPen(QColor(90, 190, 215, 115), 1.6));
        p.drawRoundedRect(kbChassis, 12.0, 12.0);

        std::vector<KeyDef> keys;

        // Top Escape row
        keys.push_back({"Esc", 146, 134, 44, 28, KeyCategory::System});

        // Row 1 (Numbers)
        const qreal y1 = 170;
        keys.push_back({"`", 146, y1, 36, 34, KeyCategory::RenderAudio});
        const char* nums[] = {"1","2","3","4","5","6","7","8","9","0"};
        for (int i = 0; i < 10; ++i) {
            keys.push_back({nums[i], 186 + i * 40.0, y1, 36, 34, KeyCategory::Inactive});
        }
        keys.push_back({"-", 586, y1, 36, 34, KeyCategory::RenderAudio});
        keys.push_back({"=", 626, y1, 36, 34, KeyCategory::RenderAudio});
        keys.push_back({"Bksp", 666, y1, 70, 34, KeyCategory::Inactive});

        // Row 2 (QWERTY)
        const qreal y2 = 208;
        keys.push_back({"Tab", 146, y2, 54, 34, KeyCategory::Inactive});
        const char* r2[] = {"Q","W","E","R","T","Y","U","I","O","P","[","]"};
        for (int i = 0; i < 12; ++i) {
            KeyCategory c = KeyCategory::Inactive;
            if (i == 1) c = KeyCategory::Movement;    // W
            if (i == 3) c = KeyCategory::CameraWorld; // R
            if (i == 4) c = KeyCategory::RenderAudio; // T
            if (i == 5) c = KeyCategory::CameraWorld; // Y
            if (i == 9) c = KeyCategory::RenderAudio; // P
            keys.push_back({r2[i], 204 + i * 40.0, y2, 36, 34, c});
        }
        keys.push_back({"\\", 684, y2, 52, 34, KeyCategory::Inactive});

        // Row 3 (ASDF)
        const qreal y3 = 246;
        keys.push_back({"Caps", 146, y3, 64, 34, KeyCategory::Inactive});
        const char* r3[] = {"A","S","D","F","G","H","J","K","L",";","'"};
        for (int i = 0; i < 11; ++i) {
            KeyCategory c = KeyCategory::Inactive;
            if (i <= 2) c = KeyCategory::Movement;    // A S D
            if (i == 3) c = KeyCategory::RenderAudio; // F
            if (i == 5) c = KeyCategory::CameraWorld; // H
            if (i == 7) c = KeyCategory::CameraWorld; // K
            if (i == 8) c = KeyCategory::RenderAudio; // L
            keys.push_back({r3[i], 214 + i * 40.0, y3, 36, 34, c});
        }
        keys.push_back({"Enter", 654, y3, 82, 34, KeyCategory::System});

        // Row 4 (ZXCV)
        const qreal y4 = 284;
        keys.push_back({"Shift", 146, y4, 82, 34, KeyCategory::Movement});
        const char* r4[] = {"Z","X","C","V","B","N","M",",",".","/"};
        for (int i = 0; i < 10; ++i) {
            KeyCategory c = KeyCategory::Inactive;
            if (i == 2) c = KeyCategory::CameraWorld; // C
            if (i == 4) c = KeyCategory::CameraWorld; // B
            if (i == 6) c = KeyCategory::RenderAudio; // M
            keys.push_back({r4[i], 232 + i * 40.0, y4, 36, 34, c});
        }
        keys.push_back({"Shift", 632, y4, 104, 34, KeyCategory::Inactive});

        // Row 5 (Modifiers & Space)
        const qreal y5 = 322;
        keys.push_back({"Ctrl", 146, y5, 52, 34, KeyCategory::Movement});
        keys.push_back({"Win", 202, y5, 44, 34, KeyCategory::Inactive});
        keys.push_back({"Alt", 250, y5, 48, 34, KeyCategory::System});
        keys.push_back({"Space", 302, y5, 240, 34, KeyCategory::Movement});
        keys.push_back({"Alt", 546, y5, 48, 34, KeyCategory::Inactive});
        keys.push_back({"Fn", 598, y5, 44, 34, KeyCategory::Inactive});
        keys.push_back({"Ctrl", 646, y5, 90, 34, KeyCategory::Inactive});

        for (const auto& k : keys) {
            drawKey(p, k);
        }

        // --- Left-side callouts ---
        drawLeaderCallout(p, {146, 148}, {122, 148}, {116, 148},
                          Qt::AlignRight | Qt::AlignVCenter, "Esc", "Pause", categoryAccent(KeyCategory::System));
        drawLeaderCallout(p, {146, 187}, {122, 187}, {116, 187},
                          Qt::AlignRight | Qt::AlignVCenter, "`", "HUD", categoryAccent(KeyCategory::RenderAudio));
        drawLeaderCallout(p, {146, 301}, {122, 301}, {116, 301},
                          Qt::AlignRight | Qt::AlignVCenter, "Shift", "Sprint", categoryAccent(KeyCategory::Movement));
        drawLeaderCallout(p, {146, 339}, {122, 339}, {116, 339},
                          Qt::AlignRight | Qt::AlignVCenter, "Ctrl", "Descend", categoryAccent(KeyCategory::Movement));

        // --- Top callouts (two staggered rows, strictly vertical inside chassis) ---
        drawLeaderCallout(p, {262, 208}, {262, 110}, {192, 86},
                          Qt::AlignHCenter | Qt::AlignTop, "W A S D", "Move / Strafe", categoryAccent(KeyCategory::Movement));
        drawLeaderCallout(p, {342, 208}, {342, 116}, {255, 42},
                          Qt::AlignHCenter | Qt::AlignTop, "R", "Regen World", categoryAccent(KeyCategory::CameraWorld));
        drawLeaderCallout(p, {382, 208}, {382, 110}, {360, 86},
                          Qt::AlignHCenter | Qt::AlignTop, "T", "Tessellation", categoryAccent(KeyCategory::RenderAudio));
        drawLeaderCallout(p, {422, 208}, {422, 116}, {422, 42},
                          Qt::AlignHCenter | Qt::AlignTop, "Y", "Camera Position", categoryAccent(KeyCategory::CameraWorld));
        drawLeaderCallout(p, {446, 246}, {446, 110}, {482, 86},
                          Qt::AlignHCenter | Qt::AlignTop, "H", "Headlights", categoryAccent(KeyCategory::CameraWorld));
        drawLeaderCallout(p, {512, 246}, {512, 116}, {582, 42},
                          Qt::AlignHCenter | Qt::AlignTop, "K", "Summon Whale", categoryAccent(KeyCategory::CameraWorld));
        drawLeaderCallout(p, {582, 208}, {582, 110}, {618, 86},
                          Qt::AlignHCenter | Qt::AlignTop, "P", "Post-FX", categoryAccent(KeyCategory::RenderAudio));
        drawLeaderCallout(p, {644, 170}, {644, 116}, {725, 42},
                          Qt::AlignHCenter | Qt::AlignTop, "- / =", "Volume", categoryAccent(KeyCategory::RenderAudio));

        // --- Bottom callouts (clear corridor around Space label & pills) ---
        drawLeaderCallout(p, {274, 356}, {274, 378}, {175, 404},
                          Qt::AlignHCenter | Qt::AlignBottom, "Alt+Enter", "Fullscreen", categoryAccent(KeyCategory::System));
        drawLeaderCallout(p, {318, 318}, {318, 366}, {245, 452},
                          Qt::AlignHCenter | Qt::AlignBottom, "C", "3rd-Person View", categoryAccent(KeyCategory::CameraWorld));
        drawLeaderCallout(p, {358, 280}, {358, 372}, {348, 404},
                          Qt::AlignHCenter | Qt::AlignBottom, "F", "Wireframe", categoryAccent(KeyCategory::RenderAudio));
        drawLeaderCallout(p, {396, 318}, {396, 372}, {418, 452},
                          Qt::AlignHCenter | Qt::AlignBottom, "B", "Cycle Biome", categoryAccent(KeyCategory::CameraWorld));
        drawLeaderCallout(p, {456, 356}, {456, 376}, {472, 404},
                          Qt::AlignHCenter | Qt::AlignBottom, "Space", "Ascend", categoryAccent(KeyCategory::Movement));
        drawLeaderCallout(p, {504, 318}, {504, 366}, {565, 452},
                          Qt::AlignHCenter | Qt::AlignBottom, "M", "Toggle Music", categoryAccent(KeyCategory::RenderAudio));
        drawLeaderCallout(p, {552, 280}, {552, 372}, {615, 404},
                          Qt::AlignHCenter | Qt::AlignBottom, "L", "Shadows", categoryAccent(KeyCategory::RenderAudio));

        // --- Mouse illustration (right side) ---
        const QRectF mouseRect(816.0, 162.0, 96.0, 166.0);
        p.setBrush(QColor(8, 26, 40, 235));
        p.setPen(QPen(categoryAccent(KeyCategory::Movement), 1.8));
        p.drawRoundedRect(mouseRect, 44.0, 44.0);

        p.setPen(QPen(QColor(110, 210, 235, 160), 1.4));
        p.drawLine(QPointF(818, 228), QPointF(910, 228));
        p.drawLine(QPointF(864, 164), QPointF(864, 228));

        p.setBrush(QColor(18, 52, 72));
        p.setPen(QPen(categoryAccent(KeyCategory::Movement), 1.4));
        p.drawRoundedRect(QRectF(858.0, 184.0, 12.0, 26.0), 5.0, 5.0);

        p.setPen(QPen(QColor(160, 232, 248, 175), 1.5, Qt::SolidLine, Qt::RoundCap));
        const QPointF mc(864, 278);
        p.drawLine(mc + QPointF(-14, 0), mc + QPointF(14, 0));
        p.drawLine(mc + QPointF(0, -14), mc + QPointF(0, 14));

        drawLeaderCallout(p, {898, 278}, {934, 278}, {942, 278},
                          Qt::AlignLeft | Qt::AlignVCenter, "Mouse", "Look / Camera", categoryAccent(KeyCategory::Movement));
    }

    void drawGamepad(QPainter& p) const {
        const QPointF c(550.0, 268.0);

        // Triggers (LT / RT)
        p.setBrush(QColor(20, 58, 76, 225));
        p.setPen(QPen(categoryAccent(KeyCategory::Movement), 1.6));
        p.drawRoundedRect(QRectF(c.x() - 148, c.y() - 126, 62, 24), 8, 8);
        p.drawRoundedRect(QRectF(c.x() + 86,  c.y() - 126, 62, 24), 8, 8);

        // Bumpers (LB / RB)
        p.setBrush(QColor(14, 42, 60, 235));
        p.setPen(QPen(categoryAccent(KeyCategory::CameraWorld), 1.6));
        p.drawRoundedRect(QRectF(c.x() - 154, c.y() - 98, 74, 20), 9, 9);
        p.setPen(QPen(categoryAccent(KeyCategory::Movement), 1.6));
        p.drawRoundedRect(QRectF(c.x() + 80,  c.y() - 98, 74, 20), 9, 9);

        // Gamepad body silhouette
        QPainterPath body;
        body.moveTo(c.x() - 115, c.y() - 78);
        body.cubicTo(c.x() - 45,  c.y() - 88, c.x() + 45,  c.y() - 88, c.x() + 115, c.y() - 78);
        body.cubicTo(c.x() + 172, c.y() - 68, c.x() + 194, c.y() + 18, c.x() + 178, c.y() + 94);
        body.cubicTo(c.x() + 166, c.y() + 138, c.x() + 124, c.y() + 136, c.x() + 102, c.y() + 94);
        body.cubicTo(c.x() + 84,  c.y() + 62,  c.x() + 56,  c.y() + 54,  c.x(),       c.y() + 54);
        body.cubicTo(c.x() - 56,  c.y() + 54,  c.x() - 84,  c.y() + 62,  c.x() - 102, c.y() + 94);
        body.cubicTo(c.x() - 124, c.y() + 136, c.x() - 166, c.y() + 138, c.x() - 178, c.y() + 94);
        body.cubicTo(c.x() - 194, c.y() + 18,  c.x() - 172, c.y() - 68,  c.x() - 115, c.y() - 78);
        body.closeSubpath();

        p.setBrush(QColor(8, 24, 38, 240));
        p.setPen(QPen(QColor(102, 202, 228, 175), 2.0));
        p.drawPath(body);

        // Trigger/bumper labels
        p.setFont(QFont("Segoe UI", 8, QFont::Bold));
        p.setPen(QColor(215, 245, 255));
        p.drawText(QRectF(c.x() - 148, c.y() - 126, 62, 24), Qt::AlignCenter, "LT / L2");
        p.drawText(QRectF(c.x() + 86,  c.y() - 126, 62, 24), Qt::AlignCenter, "RT / R2");
        p.drawText(QRectF(c.x() - 154, c.y() - 98,  74, 20), Qt::AlignCenter, "LB / L1");
        p.drawText(QRectF(c.x() + 80,  c.y() - 98,  74, 20), Qt::AlignCenter, "RB / R1");

        // Left Stick (L3)
        const QPointF lStick(c.x() - 112, c.y() - 22);
        p.setBrush(QColor(14, 42, 58));
        p.setPen(QPen(categoryAccent(KeyCategory::Movement), 2.0));
        p.drawEllipse(lStick, 26, 26);
        p.drawEllipse(lStick, 17, 17);
        p.setPen(QColor(225, 248, 255));
        p.drawText(QRectF(lStick.x() - 16, lStick.y() - 10, 32, 20), Qt::AlignCenter, "L");

        // Right Stick (R3)
        const QPointF rStick(c.x() + 62, c.y() + 26);
        p.setBrush(QColor(14, 42, 58));
        p.setPen(QPen(categoryAccent(KeyCategory::Movement), 2.0));
        p.drawEllipse(rStick, 26, 26);
        p.drawEllipse(rStick, 17, 17);
        p.setPen(QColor(225, 248, 255));
        p.drawText(QRectF(rStick.x() - 16, rStick.y() - 10, 32, 20), Qt::AlignCenter, "R");

        // D-Pad
        const QPointF dpad(c.x() - 62, c.y() + 26);
        p.setBrush(QColor(16, 48, 62));
        p.setPen(QPen(categoryAccent(KeyCategory::RenderAudio), 1.6));
        p.drawRoundedRect(QRectF(dpad.x() - 8,  dpad.y() - 24, 16, 48), 3, 3);
        p.drawRoundedRect(QRectF(dpad.x() - 24, dpad.y() - 8,  48, 16), 3, 3);

        // Center View / Start pills
        const QPointF viewBtn(c.x() - 34, c.y() - 26);
        const QPointF startBtn(c.x() + 34, c.y() - 26);
        p.setBrush(QColor(16, 46, 64));
        p.setPen(QPen(categoryAccent(KeyCategory::RenderAudio), 1.5));
        p.drawRoundedRect(QRectF(viewBtn.x() - 15, viewBtn.y() - 8, 30, 16), 7, 7);

        p.setPen(QPen(categoryAccent(KeyCategory::System), 1.8));
        p.drawRoundedRect(QRectF(startBtn.x() - 15, startBtn.y() - 8, 30, 16), 7, 7);

        // Center emblem
        p.setBrush(QColor(18, 58, 78, 160));
        p.setPen(QPen(QColor(95, 205, 230, 110), 1.2));
        p.drawEllipse(QPointF(c.x(), c.y() - 52), 13, 13);

        // ABXY Face buttons
        const QPointF abxy(c.x() + 112, c.y() - 22);
        auto drawFaceBtn = [&](const QPointF& pos, const QString& lbl, const QColor& col) {
            p.setBrush(QColor(col.red() / 4 + 10, col.green() / 4 + 14, col.blue() / 4 + 20));
            p.setPen(QPen(col, 1.8));
            p.drawEllipse(pos, 12.5, 12.5);
            p.setPen(QColor(240, 250, 255));
            p.setFont(QFont("Segoe UI", 8, QFont::Bold));
            p.drawText(QRectF(pos.x() - 12, pos.y() - 10, 24, 20), Qt::AlignCenter, lbl);
        };
        const QPointF btnY = abxy + QPointF(0, -24);
        const QPointF btnX = abxy + QPointF(-24, 0);
        const QPointF btnB = abxy + QPointF(24, 0);
        const QPointF btnA = abxy + QPointF(0, 24);
        drawFaceBtn(btnY, "Y", categoryAccent(KeyCategory::CameraWorld));
        drawFaceBtn(btnX, "X", categoryAccent(KeyCategory::RenderAudio));
        drawFaceBtn(btnB, "B", categoryAccent(KeyCategory::Movement));
        drawFaceBtn(btnA, "A", categoryAccent(KeyCategory::Movement));

        // --- Left Column Callouts ---
        drawLeaderCallout(p, {c.x() - 148, c.y() - 114}, {345, 154}, {318, 92},
                          Qt::AlignRight | Qt::AlignVCenter, "LT / L2", "Descend / Dive", categoryAccent(KeyCategory::Movement));
        drawLeaderCallout(p, {c.x() - 154, c.y() - 88},  {345, 180}, {318, 148},
                          Qt::AlignRight | Qt::AlignVCenter, "LB / L1", "Summon Whale", categoryAccent(KeyCategory::CameraWorld));
        drawLeaderCallout(p, {viewBtn.x(), viewBtn.y() - 8}, {viewBtn.x(), 204}, {318, 204},
                          Qt::AlignRight | Qt::AlignVCenter, "View / Share", "Toggle HUD", categoryAccent(KeyCategory::RenderAudio));
        drawLeaderCallout(p, {lStick.x() - 26, lStick.y()}, {345, 246}, {318, 260},
                          Qt::AlignRight | Qt::AlignVCenter, "Left Stick / L3", "Move · Click: 3rd-Person", categoryAccent(KeyCategory::Movement));
        drawLeaderCallout(p, {dpad.x(), dpad.y() - 20},  {365, 294}, {318, 326},
                          Qt::AlignRight | Qt::AlignVCenter, "D-Pad Up / Down", "Volume + / -", categoryAccent(KeyCategory::RenderAudio));
        drawLeaderCallout(p, {dpad.x() - 22, dpad.y()},  {365, 320}, {318, 380},
                          Qt::AlignRight | Qt::AlignVCenter, "D-Pad Left", "Toggle Shadows", categoryAccent(KeyCategory::RenderAudio));
        drawLeaderCallout(p, {dpad.x() + 18, dpad.y() + 6}, {380, 434}, {318, 434},
                          Qt::AlignRight | Qt::AlignVCenter, "D-Pad Right", "Toggle Music", categoryAccent(KeyCategory::RenderAudio));

        // --- Right Column Callouts ---
        drawLeaderCallout(p, {c.x() + 148, c.y() - 114}, {755, 154}, {782, 92},
                          Qt::AlignLeft | Qt::AlignVCenter, "RT / R2", "Ascend / Surface", categoryAccent(KeyCategory::Movement));
        drawLeaderCallout(p, {c.x() + 154, c.y() - 88},  {755, 180}, {782, 148},
                          Qt::AlignLeft | Qt::AlignVCenter, "RB / R1", "Sprint / Boost", categoryAccent(KeyCategory::Movement));
        drawLeaderCallout(p, {startBtn.x(), startBtn.y() - 8}, {startBtn.x(), 204}, {782, 204},
                          Qt::AlignLeft | Qt::AlignVCenter, "Start / Options", "Pause Menu", categoryAccent(KeyCategory::System));
        drawLeaderCallout(p, {btnY.x() + 12, btnY.y()},  {755, 222}, {782, 260},
                          Qt::AlignLeft | Qt::AlignVCenter, "Y / Triangle", "Cycle Biome", categoryAccent(KeyCategory::CameraWorld));
        drawLeaderCallout(p, {btnX.x(), btnX.y() + 12},  {748, 296}, {782, 316},
                          Qt::AlignLeft | Qt::AlignVCenter, "X / Square", "Toggle Post-FX", categoryAccent(KeyCategory::RenderAudio));
        drawLeaderCallout(p, {btnB.x() + 8, btnB.y() + 8}, {755, 358}, {782, 372},
                          Qt::AlignLeft | Qt::AlignVCenter, "A / B", "Ascend / Descend", categoryAccent(KeyCategory::Movement));
        drawLeaderCallout(p, {rStick.x() + 22, rStick.y() + 10}, {735, 428}, {782, 428},
                          Qt::AlignLeft | Qt::AlignVCenter, "Right Stick / R3", "Look · Click: Wireframe", categoryAccent(KeyCategory::Movement));
    }

    void drawLegend(QPainter& p) const {
        struct Item { QString text; KeyCategory cat; };
        const Item items[] = {
            {"Movement & Camera", KeyCategory::Movement},
            {"World & View",      KeyCategory::CameraWorld},
            {"Render & Audio",    KeyCategory::RenderAudio},
            {"System",            KeyCategory::System}
        };

        p.setFont(QFont("Segoe UI", 9));
        qreal x = 285.0;
        const qreal y = 506.0;
        for (const auto& it : items) {
            const QColor c = categoryAccent(it.cat);
            p.setBrush(c);
            p.setPen(Qt::NoPen);
            p.drawEllipse(QPointF(x, y - 3.5), 4.0, 4.0);
            p.setPen(QColor(185, 220, 235, 210));
            p.drawText(QPointF(x + 10.0, y), it.text);
            x += 145.0;
        }
    }

    int m_mode = 0;
};

PauseMenuOverlay::PauseMenuOverlay(QWidget* parent)
    : QWidget(parent) {
    setAttribute(Qt::WA_StyledBackground, false);
    setFocusPolicy(Qt::NoFocus);

    setStyleSheet(
        "QLabel { color: rgb(218, 245, 255); font-family: 'Segoe UI'; background: transparent; }"
        "QPushButton[role='menu'] {"
        "  background-color: rgba(10, 36, 52, 200);"
        "  color: rgb(215, 242, 255);"
        "  border: 1px solid rgba(90, 195, 220, 95);"
        "  border-left: 4px solid rgba(90, 195, 220, 95);"
        "  border-radius: 8px;"
        "  font-family: 'Segoe UI';"
        "  font-size: 16px;"
        "  font-weight: 600;"
        "  letter-spacing: 1px;"
        "  padding: 10px 24px;"
        "  text-align: center;"
        "}"
        "QPushButton[role='menu'][active='true'] {"
        "  background-color: rgba(14, 62, 76, 220);"
        "  border: 1px solid rgba(95, 235, 175, 190);"
        "  border-left: 5px solid rgb(90, 240, 175);"
        "}"
        "QPushButton[role='menu'][selected='true'] {"
        "  background-color: rgba(24, 92, 118, 235);"
        "  color: rgb(255, 255, 255);"
        "  border: 1px solid rgba(125, 240, 250, 230);"
        "  border-left: 5px solid rgb(115, 245, 235);"
        "}"
        "QPushButton[role='menu']:disabled {"
        "  background-color: rgba(8, 24, 34, 130);"
        "  color: rgba(135, 165, 180, 120);"
        "  border: 1px solid rgba(70, 115, 135, 60);"
        "  border-left: 4px solid rgba(70, 115, 135, 60);"
        "}"
        "QPushButton[role='tab'] {"
        "  background-color: rgba(10, 32, 46, 185);"
        "  color: rgba(185, 224, 240, 200);"
        "  border: 1px solid rgba(85, 175, 205, 85);"
        "  border-radius: 6px;"
        "  font-family: 'Segoe UI';"
        "  font-size: 14px;"
        "  font-weight: 600;"
        "  padding: 8px 24px;"
        "}"
        "QPushButton[role='tab'][active='true'] {"
        "  background-color: rgba(24, 98, 124, 235);"
        "  color: rgb(255, 255, 255);"
        "  border: 1px solid rgba(115, 240, 245, 220);"
        "}"
        "QPushButton[role='back'] {"
        "  background-color: rgba(12, 38, 54, 210);"
        "  color: rgb(215, 242, 255);"
        "  border: 1px solid rgba(95, 200, 225, 120);"
        "  border-radius: 7px;"
        "  font-family: 'Segoe UI';"
        "  font-size: 14px;"
        "  font-weight: 600;"
        "  padding: 8px 28px;"
        "}"
        "QPushButton[role='back']:hover {"
        "  background-color: rgba(24, 92, 118, 235);"
        "  border-color: rgba(125, 240, 250, 230);"
        "}"
        );

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(36, 28, 36, 24);
    root->setSpacing(14);

    // --- Top Center Large Logo ---
    auto* headerLayout = new QVBoxLayout();
    headerLayout->setAlignment(Qt::AlignHCenter);
    headerLayout->setSpacing(6);

    m_logoIconLabel = new QLabel(this);
    m_logoIconLabel->setAlignment(Qt::AlignCenter);
    m_logoIconLabel->setFixedSize(92, 92);

    auto* logoTitle = new QLabel("DEEP DIVE", this);
    logoTitle->setAlignment(Qt::AlignCenter);
    logoTitle->setStyleSheet(
        "font-size: 38px; font-weight: 700; letter-spacing: 8px; color: rgb(225, 249, 255);");

    auto* subtitle = new QLabel("PAUSED", this);
    subtitle->setAlignment(Qt::AlignCenter);
    subtitle->setStyleSheet(
        "font-size: 12px; font-weight: 600; letter-spacing: 5px; color: rgba(115, 230, 240, 190);");

    headerLayout->addWidget(m_logoIconLabel, 0, Qt::AlignCenter);
    headerLayout->addWidget(logoTitle, 0, Qt::AlignCenter);
    headerLayout->addWidget(subtitle, 0, Qt::AlignCenter);
    root->addLayout(headerLayout);

    // --- Stacked Pages (0 = Main Menu, 1 = Controls, 2 = Multiplayer) ---
    m_stack = new QStackedWidget(this);
    m_stack->setStyleSheet("background: transparent;");

    // Page 0: Main Menu
    auto* mainPage = new QWidget(this);
    auto* mainLayout = new QVBoxLayout(mainPage);
    mainLayout->setAlignment(Qt::AlignCenter);
    mainLayout->setSpacing(12);

    const QString labels[] = {
        "Resume",
        "Multiplayer",
        "Photo Mode",
        "Controls",
        "Exit to Desktop"
    };

    for (int i = 0; i < 5; ++i) {
        auto* btn = new QPushButton(labels[i], mainPage);
        btn->setProperty("role", "menu");
        btn->setProperty("selected", i == 0);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setFixedSize(340, 48);
        btn->installEventFilter(this);

        connect(btn, &QPushButton::clicked, this, [this, i]() {
            setSelectedMenuIndex(i);
            activateSelected();
        });

        m_menuButtons.push_back(btn);
        mainLayout->addWidget(btn, 0, Qt::AlignCenter);
    }

    auto* mainHint = new QLabel("[W/S or D-Pad] Navigate    [Enter / A] Select    [Esc / Start] Resume", mainPage);
    mainHint->setAlignment(Qt::AlignCenter);
    mainHint->setStyleSheet("font-size: 12px; color: rgba(175, 218, 232, 165); margin-top: 16px;");
    mainLayout->addWidget(mainHint, 0, Qt::AlignCenter);

    m_stack->addWidget(mainPage);

    // Page 1: Controls (2 Screens: Keyboard & Mouse / Gamepad)
    auto* controlsPage = new QWidget(this);
    auto* controlsLayout = new QVBoxLayout(controlsPage);
    controlsLayout->setContentsMargins(0, 4, 0, 0);
    controlsLayout->setSpacing(10);

    auto* tabsRow = new QHBoxLayout();
    tabsRow->setAlignment(Qt::AlignCenter);
    tabsRow->setSpacing(12);

    m_tabKeyboardBtn = new QPushButton("Keyboard && Mouse", controlsPage);
    m_tabKeyboardBtn->setProperty("role", "tab");
    m_tabKeyboardBtn->setFocusPolicy(Qt::NoFocus);
    m_tabKeyboardBtn->setCursor(Qt::PointingHandCursor);

    m_tabGamepadBtn = new QPushButton("Gamepad", controlsPage);
    m_tabGamepadBtn->setProperty("role", "tab");
    m_tabGamepadBtn->setFocusPolicy(Qt::NoFocus);
    m_tabGamepadBtn->setCursor(Qt::PointingHandCursor);

    connect(m_tabKeyboardBtn, &QPushButton::clicked, this, [this]() { setControlsTab(0); });
    connect(m_tabGamepadBtn,  &QPushButton::clicked, this, [this]() { setControlsTab(1); });

    tabsRow->addWidget(m_tabKeyboardBtn);
    tabsRow->addWidget(m_tabGamepadBtn);
    controlsLayout->addLayout(tabsRow);

    m_diagram = new ControlsDiagramWidget(controlsPage);
    controlsLayout->addWidget(m_diagram, 1);

    auto* bottomRow = new QHBoxLayout();
    bottomRow->setAlignment(Qt::AlignCenter);
    bottomRow->setSpacing(20);

    m_backBtn = new QPushButton("Back", controlsPage);
    m_backBtn->setProperty("role", "back");
    m_backBtn->setFocusPolicy(Qt::NoFocus);
    m_backBtn->setCursor(Qt::PointingHandCursor);
    connect(m_backBtn, &QPushButton::clicked, this, &PauseMenuOverlay::showMainPage);

    auto* controlsHint = new QLabel("[Left/Right or LB/RB] Switch Screen    [Esc / B] Back", controlsPage);
    controlsHint->setStyleSheet("font-size: 12px; color: rgba(175, 218, 232, 165);");

    bottomRow->addWidget(m_backBtn);
    bottomRow->addWidget(controlsHint);
    controlsLayout->addLayout(bottomRow);

    m_stack->addWidget(controlsPage);

    // Page 2: Local Split-Screen Multiplayer
    auto* mpPage = new QWidget(this);
    auto* mpLayout = new QVBoxLayout(mpPage);
    mpLayout->setAlignment(Qt::AlignCenter);
    mpLayout->setSpacing(11);

    auto* mpTitle = new QLabel("LOCAL MULTIPLAYER (HORIZONTAL SPLIT-SCREEN)", mpPage);
    mpTitle->setAlignment(Qt::AlignCenter);
    mpTitle->setStyleSheet(
        "font-size: 15px; font-weight: 700; letter-spacing: 3px; color: rgb(135, 238, 250);");
    mpLayout->addWidget(mpTitle, 0, Qt::AlignCenter);

    m_mpStatusLabel = new QLabel("Gamepads detected: 0", mpPage);
    m_mpStatusLabel->setAlignment(Qt::AlignCenter);
    m_mpStatusLabel->setStyleSheet(
        "font-size: 13px; font-weight: 600; color: rgba(200, 238, 250, 215); "
        "background-color: rgba(8, 30, 44, 180); border: 1px solid rgba(90, 185, 210, 90); "
        "border-radius: 6px; padding: 6px 18px;");
    mpLayout->addWidget(m_mpStatusLabel, 0, Qt::AlignCenter);

    auto* auraLegend = new QLabel(
        "Top Screen: Player 1 (Blue Aura visible to P2)    •    Bottom Screen: Player 2 (Green Aura visible to P1)",
        mpPage);
    auraLegend->setAlignment(Qt::AlignCenter);
    auraLegend->setStyleSheet("font-size: 12px; color: rgba(182, 228, 240, 195); margin-bottom: 6px;");
    mpLayout->addWidget(auraLegend, 0, Qt::AlignCenter);

    const QString mpLabels[] = {
        "Single Player",
        "Keyboard && Mouse + Gamepad",
        "Two Gamepads",
        "Reunite Players (Bring P2 to P1)",
        "Back"
    };

    for (int i = 0; i < 5; ++i) {
        auto* btn = new QPushButton(mpLabels[i], mpPage);
        btn->setProperty("role", "menu");
        btn->setProperty("selected", i == 0);
        btn->setProperty("active", false);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setFixedSize(440, 46);
        btn->installEventFilter(this);

        connect(btn, &QPushButton::clicked, this, [this, i]() {
            if (!m_mpButtons[i]->isEnabled()) return;
            setSelectedMpIndex(i);
            activateSelected();
        });

        m_mpButtons.push_back(btn);
        mpLayout->addWidget(btn, 0, Qt::AlignCenter);
    }

    auto* mpHint = new QLabel("[W/S or D-Pad] Navigate    [Enter / A] Apply    [Esc / B] Back", mpPage);
    mpHint->setAlignment(Qt::AlignCenter);
    mpHint->setStyleSheet("font-size: 12px; color: rgba(175, 218, 232, 165); margin-top: 10px;");
    mpLayout->addWidget(mpHint, 0, Qt::AlignCenter);

    m_stack->addWidget(mpPage);
    root->addWidget(m_stack, 1);

    setControlsTab(0);
    setSelectedMenuIndex(0);
    setGamepadStatus(0, false, false);
    refreshMultiplayerUi();
    hide();
}

void PauseMenuOverlay::refreshLogo(qreal dpr) {
    if (m_logoIconLabel) {
        m_logoIconLabel->setPixmap(AppIcon::createPixmap(92, dpr));
    }
}

void PauseMenuOverlay::openMainMenu() {
    showMainPage();
    setSelectedMenuIndex(0);
    refreshLogo(devicePixelRatioF());
    show();
    raise();
}

void PauseMenuOverlay::setMultiplayerMode(int mode) {
    m_mpMode = std::clamp(mode, 0, 2);
    refreshMultiplayerUi();
}

void PauseMenuOverlay::setGamepadStatus(int connectedCount, bool pad0XInput, bool pad1XInput) {
    if (connectedCount == m_gpCount && pad0XInput == m_gp0XInput && pad1XInput == m_gp1XInput) {
        return;
    }
    m_gpCount   = connectedCount;
    m_gp0XInput = pad0XInput;
    m_gp1XInput = pad1XInput;
    refreshMultiplayerUi();
}

bool PauseMenuOverlay::isControlsPage() const {
    return m_stack && m_stack->currentIndex() == 1;
}

bool PauseMenuOverlay::isMultiplayerPage() const {
    return m_stack && m_stack->currentIndex() == 2;
}

void PauseMenuOverlay::showMainPage() {
    if (m_stack) {
        m_stack->setCurrentIndex(0);
    }
}

void PauseMenuOverlay::showControlsPage() {
    if (m_stack) {
        m_stack->setCurrentIndex(1);
    }
    setControlsTab(m_controlsTab);
}

void PauseMenuOverlay::showMultiplayerPage() {
    if (m_stack) {
        m_stack->setCurrentIndex(2);
    }
    refreshMultiplayerUi();
    setSelectedMpIndex(m_mpMode);
}

void PauseMenuOverlay::refreshMultiplayerUi() {
    // Update main menu Multiplayer label with active indicator
    if (m_menuButtons.size() > 1 && m_menuButtons[1]) {
        m_menuButtons[1]->setText(m_mpMode == 0 ? "Multiplayer" : "Multiplayer  (2P Active)");
    }

    if (m_mpStatusLabel) {
        QString statusText;
        if (m_gpCount <= 0) {
            statusText = "Gamepads detected: 0   —   Connect a controller for 2-player split-screen";
        } else if (m_gpCount == 1) {
            statusText = QString("Gamepads detected: 1   (Pad 1: %1)")
            .arg(m_gp0XInput ? "XInput" : "HID");
        } else {
            statusText = QString("Gamepads detected: 2   (Pad 1: %1  |  Pad 2: %2)")
            .arg(m_gp0XInput ? "XInput" : "HID")
                .arg(m_gp1XInput ? "XInput" : "HID");
        }

        const bool missingPads = (m_mpMode == 1 && m_gpCount < 1) || (m_mpMode == 2 && m_gpCount < 2);
        m_mpStatusLabel->setText(statusText);
        m_mpStatusLabel->setStyleSheet(
            missingPads
                ? "font-size: 13px; font-weight: 600; color: rgb(255, 220, 140); "
                  "background-color: rgba(46, 30, 10, 195); border: 1px solid rgba(250, 190, 85, 150); "
                  "border-radius: 6px; padding: 6px 18px;"
                : "font-size: 13px; font-weight: 600; color: rgb(185, 250, 225); "
                  "background-color: rgba(8, 34, 42, 190); border: 1px solid rgba(90, 220, 195, 130); "
                  "border-radius: 6px; padding: 6px 18px;");
    }

    if (m_mpButtons.size() >= 5) {
        const QString baseNames[3] = {
            "Single Player",
            "Keyboard && Mouse + Gamepad",
            "Two Gamepads"
        };
        for (int i = 0; i < 3; ++i) {
            const bool active = (m_mpMode == i);
            m_mpButtons[i]->setText(active ? (baseNames[i] + "   [Active]") : baseNames[i]);
            m_mpButtons[i]->setProperty("active", active);
            m_mpButtons[i]->style()->unpolish(m_mpButtons[i]);
            m_mpButtons[i]->style()->polish(m_mpButtons[i]);
        }

        const bool canReunite = (m_mpMode != 0);
        m_mpButtons[3]->setEnabled(canReunite);
        if (!canReunite && m_mpSelectedIndex == 3) {
            setSelectedMpIndex(0);
        }
    }
}

void PauseMenuOverlay::setSelectedMenuIndex(int index) {
    if (m_menuButtons.empty()) return;
    const int count = static_cast<int>(m_menuButtons.size());
    m_selectedIndex = (index % count + count) % count;

    for (int i = 0; i < count; ++i) {
        QPushButton* btn = m_menuButtons[i];
        btn->setProperty("selected", i == m_selectedIndex);
        btn->style()->unpolish(btn);
        btn->style()->polish(btn);
    }
}

void PauseMenuOverlay::setSelectedMpIndex(int index) {
    if (m_mpButtons.empty()) return;
    const int count = static_cast<int>(m_mpButtons.size());
    int next = (index % count + count) % count;
    if (!m_mpButtons[next]->isEnabled()) {
        next = (next + 1) % count;
    }
    m_mpSelectedIndex = next;

    for (int i = 0; i < count; ++i) {
        QPushButton* btn = m_mpButtons[i];
        btn->setProperty("selected", i == m_mpSelectedIndex);
        btn->style()->unpolish(btn);
        btn->style()->polish(btn);
    }
}

void PauseMenuOverlay::setControlsTab(int tabIndex) {
    m_controlsTab = std::clamp(tabIndex, 0, 1);
    if (m_diagram) {
        m_diagram->setMode(m_controlsTab);
    }

    auto refreshTab = [](QPushButton* btn, bool active) {
        if (!btn) return;
        btn->setProperty("active", active);
        btn->style()->unpolish(btn);
        btn->style()->polish(btn);
    };
    refreshTab(m_tabKeyboardBtn, m_controlsTab == 0);
    refreshTab(m_tabGamepadBtn,  m_controlsTab == 1);
}

void PauseMenuOverlay::navigateVertical(int delta) {
    if (delta == 0 || isControlsPage()) return;

    if (isMultiplayerPage()) {
        if (m_mpButtons.empty()) return;
        const int count = static_cast<int>(m_mpButtons.size());
        const int step = (delta > 0) ? 1 : -1;
        int idx = m_mpSelectedIndex;
        for (int tries = 0; tries < count; ++tries) {
            idx = (idx + step + count) % count;
            if (m_mpButtons[idx]->isEnabled()) {
                setSelectedMpIndex(idx);
                break;
            }
        }
        return;
    }

    setSelectedMenuIndex(m_selectedIndex + delta);
}

void PauseMenuOverlay::navigateHorizontal(int delta) {
    if (!isControlsPage() || delta == 0) return;
    setControlsTab((m_controlsTab + (delta > 0 ? 1 : -1) + 2) % 2);
}

void PauseMenuOverlay::activateSelected() {
    if (isControlsPage()) {
        showMainPage();
        return;
    }

    if (isMultiplayerPage()) {
        switch (m_mpSelectedIndex) {
        case 0:
        case 1:
        case 2:
            setMultiplayerMode(m_mpSelectedIndex);
            emit multiplayerModeRequested(m_mpSelectedIndex);
            break;
        case 3:
            if (m_mpMode != 0) {
                emit reunitePlayersRequested();
            }
            break;
        case 4:
            showMainPage();
            break;
        default:
            break;
        }
        return;
    }

    switch (m_selectedIndex) {
    case 0: emit resumeRequested(); break;
    case 1: showMultiplayerPage(); break;
    case 2: emit photoModeRequested(); break;
    case 3: showControlsPage(); break;
    case 4: emit exitRequested(); break;
    default: break;
    }
}

void PauseMenuOverlay::handleBack() {
    if (isControlsPage() || isMultiplayerPage()) {
        showMainPage();
    } else {
        emit resumeRequested();
    }
}

void PauseMenuOverlay::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(3, 14, 24, 198));

    QRadialGradient glow(width() * 0.5, height() * 0.16, std::max(width(), height()) * 0.65);
    glow.setColorAt(0.0, QColor(28, 125, 155, 58));
    glow.setColorAt(0.55, QColor(6, 26, 40, 20));
    glow.setColorAt(1.0, QColor(2, 8, 14, 110));
    p.fillRect(rect(), glow);
}

bool PauseMenuOverlay::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::Enter) {
        if (isMultiplayerPage()) {
            for (int i = 0; i < static_cast<int>(m_mpButtons.size()); ++i) {
                if (m_mpButtons[i] == watched && m_mpButtons[i]->isEnabled()) {
                    setSelectedMpIndex(i);
                    break;
                }
            }
        } else if (!isControlsPage()) {
            for (int i = 0; i < static_cast<int>(m_menuButtons.size()); ++i) {
                if (m_menuButtons[i] == watched) {
                    setSelectedMenuIndex(i);
                    break;
                }
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}
