// SPDX-License-Identifier: MIT
// Copyright (c) 2026 José González Divassón
#include "CalculatorWidget.h"
#include "LcdPainter.h"
#include "Model.h"
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>

// Resources live in a static library: register them explicitly (must be done at global scope).
static void initResources() { Q_INIT_RESOURCE(voyagercalc); }

namespace vc {

static const QColor kGold(0xE3, 0xA6, 0x3A), kBlueLegend(0x5D, 0xA9, 0xE8);

const FaceGeometry *CalculatorWidget::geometry() const {
    switch (model_) { case 12: return &kFace12C; case 16: return &kFace16C; default: return &kFace15C; }
}

CalculatorWidget::CalculatorWidget(QWidget *parent) : QWidget(parent) {
    ::initResources();
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setModelId(15);
    router_.model = [this]() -> const Model & { return Model::with(model_); };
}

CalculatorWidget::~CalculatorWidget() = default;

void CalculatorWidget::setModelId(int id) {
    if (id != 12 && id != 15 && id != 16) id = 15;
    if (faceModel_ && id == model_) return;
    model_ = id;
    faceModel_ = std::make_unique<FaceModel>(*geometry());
    face_.load(QString::fromLatin1(geometry()->image));
    cache_ = QPixmap();
    updateGeometry();
    update();
}

void CalculatorWidget::setModule(std::optional<CalcModule> mod) {
    module_ = std::move(mod);
    update();
}

void CalculatorWidget::setDisplay(const DisplaySnapshot &s) {
    display_ = s;
    if (s.model && s.model != model_) setModelId(s.model);
    update();
}

QRectF CalculatorWidget::faceRect() const {
    double a = faceModel_->aspect(), w = width(), h = height();
    if (w / h > a) { double fw = h * a; return {(w - fw) / 2, 0, fw, h}; }
    double fh = w / a;
    return {0, (h - fh) / 2, w, fh};
}

QRectF CalculatorWidget::toWidget(const Rect4 &r) const {
    QRectF fr = faceRect();
    return {fr.x() + r.x * fr.width(), fr.y() + r.y * fr.height(), r.w * fr.width(), r.h * fr.height()};
}

QRectF CalculatorWidget::glassRect() const { return toWidget(geometry()->lcd); }

QRectF CalculatorWidget::badgeRect() const {
    if (!geometry()) return {};
    // Same pixel boxes as PhotoFace.badge, as fractions of the face, grown a little for a click.
    struct B { int model, pw, ph, x, y, w, h; };
    static const B k[] = {
        {12, 2000, 1218, 1739, 82, 148, 148},
        {15, 2000, 1240, 1740, 113, 148, 147},
        {16, 2000, 1247, 1741, 116, 149, 147},
    };
    const B *b = nullptr;
    for (const auto &t : k) if (t.model == model_) b = &t;
    if (!b) return {};
    Rect4 r{
        b->x / double(b->pw) - 0.01,
        b->y / double(b->ph) - 0.03,
        b->w / double(b->pw) + 0.02,
        b->h / double(b->ph) + 0.06,
    };
    return toWidget(r);
}

bool CalculatorWidget::badgeContains(const QPointF &pos) const {
    const QRectF r = badgeRect();
    return r.isValid() && r.contains(pos);
}

QRectF CalculatorWidget::keyRect(int code) const {
    return faceModel_->hasKey(code) ? toWidget(faceModel_->keyRect(code)) : QRectF();
}

// The zones of a key on the photo (KeyZones.swift): its hit area split at the cap's top edge (gold legend above)
// and at the top of the blue legend on the cap's front.
void CalculatorWidget::zonesOf(int code, Rect4 *face, Rect4 *f, Rect4 *g, bool *hasF, bool *hasG) const {
    const Model &m = Model::with(model_);
    const KeySpec *k = m.key(code);
    Rect4 area = faceModel_->hitRect(code), cap = faceModel_->keyRect(code);
    const auto &geo = faceModel_->geometry();
    double capH = geo.hasKey[24] ? geo.key[24].h : cap.h;
    const ModuleKeyOverride *ov = moduleActive() ? module_->keyOverride(code) : nullptr;
    *hasF = (k && k->f[0]) || (ov && ov->hasYellow());
    *hasG = (k && k->g[0]) || (ov && ov->hasBlue());
    double minY = area.y, maxY = area.y + area.h;
    double top = *hasF ? std::min(std::max(cap.y, minY), maxY) : minY;
    double gTop = cap.y + cap.h - capH * m.gZoneFraction();
    double bottom = *hasG ? std::max(std::min(gTop, maxY), top) : maxY;
    *face = {area.x, top, area.w, bottom - top};
    *f = {area.x, minY, area.w, top - minY};
    *g = {area.x, bottom, area.w, maxY - bottom};
}

QRectF CalculatorWidget::zoneRect(int code, KeyPart part) const {
    if (!faceModel_->hasKey(code)) return {};
    Rect4 face, f, g; bool hasF, hasG;
    zonesOf(code, &face, &f, &g, &hasF, &hasG);
    switch (part) {
    case KeyPart::Face: return toWidget(face);
    case KeyPart::FLabel: return hasF ? toWidget(f) : QRectF();
    default: return hasG ? toWidget(g) : QRectF();
    }
}

QColor CalculatorWidget::lcdLift(int model) {
    // per model (Jose, 0.7.1 test13): 15C and 16C lighter grey; the 12C keeps the photo's original glass (no lift)
    return model == 12 ? QColor() : QColor(0x66, 0x66, 0x66);
}

int CalculatorWidget::keyAt(const QPointF &pos, KeyPart *part) const {
    QRectF fr = faceRect();
    if (!fr.contains(pos)) return -1;
    double px = (pos.x() - fr.x()) / fr.width(), py = (pos.y() - fr.y()) / fr.height();
    int code = faceModel_->keyAt(px, py);
    if (code < 0) return -1;
    const KeySpec *k = Model::with(model_).key(code);
    if (!k) return -1;
    if (part) {
        Rect4 face, f, g; bool hasF, hasF2;
        zonesOf(k->code, &face, &f, &g, &hasF, &hasF2);
        auto in = [&](const Rect4 &r) { return px >= r.x && px < r.x + r.w && py >= r.y && py < r.y + r.h; };
        const ModuleKeyOverride *ov = moduleActive() ? module_->keyOverride(k->code) : nullptr;
        const bool modF = ov && !ov->yellowAction.empty();
        const bool modG = ov && !ov->blueAction.empty();
        if (hasF && in(f) && (legendClicks_ || modF)) *part = KeyPart::FLabel;
        else if (hasF2 && in(g) && (legendClicks_ || modG)) *part = KeyPart::GLabel;
        else *part = KeyPart::Face;
    }
    return k->code;
}

QString CalculatorWidget::helpFor(int code, KeyPart) const {
    const KeySpec *k = Model::with(model_).key(code);
    if (!k) return {};
    QString t = shortcutHelp(*k);
    const ModuleKeyOverride *ov = moduleActive() ? module_->keyOverride(code) : nullptr;
    if (ov && !ov->yellowLabel.isEmpty()) t += QStringLiteral(" — module yellow: %1").arg(ov->yellowLabel);
    else if (k->f[0]) t += QStringLiteral(" — gold legend: f %1").arg(QString::fromUtf8(k->f));
    if (ov && !ov->blueLabel.isEmpty()) t += QStringLiteral(" — module blue: %1").arg(QString(ov->blueLabel).replace(QLatin1Char('\n'), QLatin1Char(' ')));
    else if (k->g[0]) t += QStringLiteral(" — blue legend: g %1").arg(QString::fromUtf8(k->g));
    return t;
}

void CalculatorWidget::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.fillRect(rect(), QColor(0x1C, 0x17, 0x14));
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.setRenderHint(QPainter::Antialiasing, true);
    QRectF fr = faceRect();
    QSize px = fr.size().toSize() * devicePixelRatioF();
    if (cache_.isNull() || cache_.size() != px) {
        cache_ = QPixmap::fromImage(face_.scaled(px, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        cache_.setDevicePixelRatio(devicePixelRatioF());
    }
    p.drawPixmap(fr.topLeft(), cache_);
    if (const QColor lift = lcdLift(model_); lift.isValid()) {
        // the LCD background: the photo's glass lifted to a lighter grey (fixed per model, no option).
        // Screen blend keeps the photo's texture and edges; the segments are drawn on top, unchanged.
        p.save();
        p.setCompositionMode(QPainter::CompositionMode_Screen);
        QRectF g = glassRect();
        p.setPen(Qt::NoPen); p.setBrush(lift);
        p.drawRoundedRect(g, g.height() * 0.04, g.height() * 0.04);
        p.restore();
    }
    paintLcd(p, glassRect(), display_);

    // module overlay plate (matte-black silicone overlay with keycap cutouts + custom yellow/blue labels)
    if (moduleActive()) paintModuleOverlay(p, fr);

    // pressed keys sink: shadow where the cap was, the cap shifted down and darkened
    for (int c : pressed_) {
        int code = c == 35 ? 25 : c;
        if (!faceModel_->hasKey(code)) continue;
        QRectF cap = keyRect(code);
        double dy = std::max(1.0, cap.height() * 0.045), corner = std::min(cap.width(), cap.height()) * 0.08;
        p.save();
        QPainterPath shadow; shadow.addRoundedRect(cap, corner, corner);
        p.fillPath(shadow, QColor(0, 0, 0, int(0.55 * 255)));
        QPainterPath clip; clip.addRoundedRect(QRectF(cap.x(), cap.y() + dy, cap.width(), cap.height() - dy), corner, corner);
        p.setClipPath(clip);
        p.drawPixmap(QPointF(fr.x(), fr.y() + dy), cache_);
        p.fillPath(clip, QColor(0, 0, 0, int(0.12 * 255)));
        // If this pressed key has a custom module blue bevel, shift it down with the cap
        if (moduleActive()) {
            if (const ModuleKeyOverride *ov = module_->keyOverride(code); ov && !ov->blueLabel.isEmpty()) {
                const auto &geo = faceModel_->geometry();
                double capH = geo.hasKey[24] ? toWidget(geo.key[24]).height() : cap.height();
                double gH = capH * Model::with(model_).gZoneFraction();
                QRectF bevel(cap.x() + cap.width() * 0.04, cap.bottom() - gH + dy, cap.width() * 0.92, gH - cap.height() * 0.03);
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(0x1C, 0x1D, 0x20));
                p.drawRoundedRect(bevel, corner * 0.5, corner * 0.5);
                QFont bf = font();
                bf.setFamily(QStringLiteral("Helvetica Neue"));
                bf.setBold(true);
                const bool twoLine = ov->blueLabel.contains(QLatin1Char('\n'));
                bf.setPixelSize(std::max(7, int(std::round(bevel.height() * (twoLine ? 0.38 : 0.46) * module_->blueLabelScale))));
                p.setFont(bf);
                p.setPen(QColor(0x3E, 0x9C, 0xDD));
                p.drawText(bevel.adjusted(1, 0, -1, 0), Qt::AlignCenter | Qt::TextWordWrap, ov->blueLabel);
            }
        }
        p.restore();
    }
    // latched keys: a gold frame
    for (int c : latched_) {
        int code = c == 35 ? 25 : c;
        if (!faceModel_->hasKey(code)) continue;
        QRectF cap = keyRect(code).adjusted(-1, -1, 1, 1);
        p.setPen(QPen(kGold, std::max(1.5, cap.height() * 0.07)));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(cap, cap.height() * 0.12, cap.height() * 0.12);
    }
    // hover: the legend under the pointer lit, the keyboard shortcut over the cap
    if (hoverCode_ >= 0) {
        const KeySpec *k = Model::with(model_).key(hoverCode_);
        if (k && hoverPart_ != KeyPart::Face) {
            // 0.7.1: a brighter highlight (fill + outline) so the clickable legend is obvious
            QRectF r = zoneRect(hoverCode_, hoverPart_);
            QColor c = hoverPart_ == KeyPart::FLabel ? kGold : kBlueLegend, line = c.lighter(125);
            c.setAlphaF(0.40); line.setAlphaF(0.95);
            p.setPen(QPen(line, std::max(1.2, r.height() * 0.06))); p.setBrush(c);
            p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
        } else if (k && k->nShortcuts > 0 && showKeyHelp_) {
            QRectF cap = keyRect(hoverCode_);
            QString hint = shortcutHint(*k);
            QFont f = font(); f.setBold(true); f.setPixelSize(int(std::max(9.0, cap.height() * 0.28)));
            p.setFont(f);
            QFontMetricsF fm(f);
            double w = fm.horizontalAdvance(hint) + 10, h = fm.height() + 2;
            QRectF bubble(cap.center().x() - w / 2, zoneRect(hoverCode_, KeyPart::Face).top(), w, h);
            p.setPen(Qt::NoPen); p.setBrush(QColor(0, 0, 0, 190));
            p.drawRoundedRect(bubble, h / 2, h / 2);
            p.setPen(Qt::white);
            p.drawText(bubble, Qt::AlignCenter, hint);
        }
    }
}

static void fitAndDrawText(QPainter &p, const QRectF &box, const QString &text, const QColor &color, double basePx, bool bold, bool italic = false) {
    QFont f = p.font();
    f.setFamily(QStringLiteral("Helvetica Neue"));
    f.setBold(bold);
    f.setItalic(italic);
    int px = std::max(7, int(std::round(basePx)));
    const bool multiLine = text.contains(QLatin1Char('\n'));
    const QStringList lines = text.split(QLatin1Char('\n'));
    while (px > 6) {
        f.setPixelSize(px);
        QFontMetricsF fm(f);
        double maxW = 0.0;
        for (const QString &ln : lines) maxW = std::max(maxW, fm.horizontalAdvance(ln));
        double totalH = fm.height() * lines.size() * (multiLine ? 0.92 : 1.0);
        if (maxW <= box.width() * 0.96 && totalH <= box.height() * 1.04) break;
        px--;
    }
    f.setPixelSize(px);
    p.setFont(f);
    p.setPen(color);
    p.drawText(box, Qt::AlignCenter, text);
}

void CalculatorWidget::paintModuleOverlay(QPainter &p, const QRectF &fr) const {
    if (!moduleActive()) return;
    const Model &m = Model::with(model_);
    const auto &geo = faceModel_->geometry();
    if (!geo.hasKey[0] || !geo.hasKey[9] || !geo.hasKey[36]) return;

    // Compute the keyboard overlay bounds from row 1..4 key geometry
    double minX = 1e9, minY = 1e9, maxX = -1e9, maxY = -1e9;
    for (int code = 0; code < 40; ++code) {
        if (code == 35) continue; // ENTER bottom alias (same rect as 25)
        const KeySpec *kp = m.key(code);
        if (!kp || !faceModel_->hasKey(code)) continue;
        const KeySpec &k = *kp;
        QRectF cap = keyRect(k.code);
        Rect4 faceR, fR, gR; bool hasF = false, hasG = false;
        zonesOf(k.code, &faceR, &fR, &gR, &hasF, &hasG);
        QRectF fBox = toWidget(fR);
        minX = std::min(minX, cap.left());
        maxX = std::max(maxX, cap.right());
        minY = std::min(minY, hasF ? fBox.top() : cap.top());
        maxY = std::max(maxY, cap.bottom());
    }
    const double capH = geo.hasKey[24] ? toWidget(geo.key[24]).height() : (fr.height() * 0.085);
    const double padX = capH * 0.34;
    const double padTop = capH * 0.10;
    const double padBot = capH * 0.50;
    QRectF plate(minX - padX, minY - padTop, (maxX - minX) + 2 * padX, (maxY - minY) + padTop + padBot);
    const double plateR = capH * 0.14;
    const double capR = capH * 0.10;

    // 1) Matte-black silicone overlay sheet with crisp cutouts around every keycap
    QPainterPath sheet;
    sheet.setFillRule(Qt::OddEvenFill);
    sheet.addRoundedRect(plate, plateR, plateR);
    for (int code = 0; code < 40; ++code) {
        if (code == 35) continue; // ENTER bottom alias (same rect as 25)
        const KeySpec *kp = m.key(code);
        if (!kp || !faceModel_->hasKey(code)) continue;
        const KeySpec &k = *kp;
        QRectF cap = keyRect(k.code).adjusted(-1.0, -1.0, 1.0, 1.0);
        sheet.addRoundedRect(cap, capR, capR);
    }
    p.save();
    p.setPen(QPen(QColor(0x38, 0x3A, 0x3E), std::max(1.0, capH * 0.02)));
    p.setBrush(QColor(0x1C, 0x1D, 0x20, 246));
    p.drawPath(sheet);

    // Subtle recessed rim around each keycap cutout
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(0x0D, 0x0E, 0x10), std::max(1.0, capH * 0.02)));
    for (int code = 0; code < 40; ++code) {
        if (code == 35) continue; // ENTER bottom alias (same rect as 25)
        const KeySpec *kp = m.key(code);
        if (!kp || !faceModel_->hasKey(code)) continue;
        const KeySpec &k = *kp;
        p.drawRoundedRect(keyRect(k.code).adjusted(-1.0, -1.0, 1.0, 1.0), capR, capR);
    }

    // 2) CLEAR bracket over keys 21..24 (standard HP-15C)
    if (faceModel_->hasKey(21) && faceModel_->hasKey(24)) {
        Rect4 face21, f21, g21, face24, f24, g24; bool h1, h2, h3, h4;
        zonesOf(21, &face21, &f21, &g21, &h1, &h2);
        zonesOf(24, &face24, &f24, &g24, &h3, &h4);
        QRectF r21 = toWidget(f21), r24 = toWidget(f24);
        double yLine = r21.top() + capH * 0.08;
        double xL = keyRect(21).left() + capH * 0.04;
        double xR = keyRect(24).right() - capH * 0.04;
        double mid = (xL + xR) * 0.5;
        double gap = capH * 0.52;
        p.setPen(QPen(QColor(0xD8, 0xD8, 0xD8), std::max(1.0, capH * 0.022)));
        p.drawLine(QPointF(xL, yLine + capH * 0.08), QPointF(xL, yLine));
        p.drawLine(QPointF(xL, yLine), QPointF(mid - gap, yLine));
        p.drawLine(QPointF(mid + gap, yLine), QPointF(xR, yLine));
        p.drawLine(QPointF(xR, yLine), QPointF(xR, yLine + capH * 0.08));
        QRectF lblBox(mid - gap, yLine - capH * 0.14, gap * 2, capH * 0.28);
        fitAndDrawText(p, lblBox, QStringLiteral("CLEAR"), QColor(0xE0, 0xE0, 0xE0), capH * 0.18, true);
    }

    // 3) Yellow labels above every keycap (custom module overrides + standard HP-15C labels)
    const double colPitch = faceModel_->hasKey(0) && faceModel_->hasKey(1)
        ? (keyRect(1).center().x() - keyRect(0).center().x())
        : (keyRect(0).width() * 1.4);
    for (int code = 0; code < 40; ++code) {
        if (code == 35) continue; // ENTER bottom alias (same rect as 25)
        const KeySpec *kp = m.key(code);
        if (!kp || !faceModel_->hasKey(code)) continue;
        const KeySpec &k = *kp;
        const ModuleKeyOverride *ov = module_->keyOverride(k.code);
        const bool isOverride = ov && !ov->yellowLabel.isEmpty();
        const QString yText = isOverride ? ov->yellowLabel : QString::fromUtf8(k.f);
        if (yText.isEmpty()) continue;
        Rect4 faceR, fR, gR; bool hasF = false, hasG = false;
        zonesOf(k.code, &faceR, &fR, &gR, &hasF, &hasG);
        QRectF fBox = toWidget(fR);
        // Allow slightly wider box (up to column pitch * 0.94) so labels like "Lat.Lon Load" stay crisp
        QRectF textBox(fBox.center().x() - colPitch * 0.47, fBox.top() + capH * 0.04, colPitch * 0.94, fBox.height() - capH * 0.04);
        if (k.code >= 21 && k.code <= 24) textBox.setTop(fBox.top() + capH * 0.16);
        const QColor col = isOverride ? QColor(0xF6, 0xD5, 0x5C) : QColor(0xDF, 0xB8, 0x58);
        fitAndDrawText(p, textBox, yText, col, capH * 0.27, true);
    }

    // 4) Custom blue labels on overridden keycap lower bevels (non-pressed; pressed keys draw shifted)
    for (int code = 0; code < 40; ++code) {
        if (code == 35) continue;
        const KeySpec *kp = m.key(code);
        if (!kp || !faceModel_->hasKey(code) || pressed_.contains(code)) continue;
        const KeySpec &k = *kp;
        const ModuleKeyOverride *ov = module_->keyOverride(k.code);
        if (!ov || ov->blueLabel.isEmpty()) continue;
        QRectF cap = keyRect(k.code);
        const double gH = capH * m.gZoneFraction();
        QRectF bevel(cap.x() + cap.width() * 0.04, cap.bottom() - gH, cap.width() * 0.92, gH - cap.height() * 0.03);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x1C, 0x1D, 0x20));
        p.drawRoundedRect(bevel, capR * 0.45, capR * 0.45);
        const bool twoLine = ov->blueLabel.contains(QLatin1Char('\n'));
        fitAndDrawText(p, bevel.adjusted(1, 0, -1, 0), ov->blueLabel, QColor(0x3E, 0x9C, 0xDD),
                       bevel.height() * (twoLine ? 0.38 : 0.46) * module_->blueLabelScale, true, !twoLine && ov->blueLabel.contains(QStringLiteral("→")));
    }

    // 5) Bottom-left overlay title (e.g. "HP15c Aviation Pac")
    if (!module_->overlayTitle.isEmpty()) {
        QRectF titleBox(plate.left() + padX * 0.6, maxY + capH * 0.08, colPitch * 3.0, padBot - capH * 0.12);
        QFont tf = p.font();
        tf.setFamily(QStringLiteral("Helvetica Neue"));
        tf.setBold(false);
        tf.setPixelSize(std::max(8, int(std::round(capH * 0.22))));
        p.setFont(tf);
        p.setPen(QColor(0xD2, 0xD2, 0xD2));
        p.drawText(titleBox, Qt::AlignLeft | Qt::AlignVCenter, module_->overlayTitle);
    }
    p.restore();
}

void CalculatorWidget::mousePressEvent(QMouseEvent *e) {
    setFocus();
    if (!keysEnabled_) return;
    KeyPart part;
    int c = keyAt(e->position(), &part);
    if (c < 0) {
        if (e->button() == Qt::LeftButton && badgeContains(e->position())) emit badgeClicked();
        return;
    }
    if (e->button() == Qt::RightButton || (e->button() == Qt::LeftButton && (e->modifiers() & Qt::ControlModifier))) {
        emit latchToggled(c);
        return;
    }
    if (e->button() != Qt::LeftButton) return;
    mouseKey_ = c;
    if (part == KeyPart::FLabel) emit legendPressed(c, 31);
    else if (part == KeyPart::GLabel) emit legendPressed(c, 32);
    else emit keyPressed(c);
}

void CalculatorWidget::mouseReleaseEvent(QMouseEvent *e) {
    if (e->button() == Qt::LeftButton && mouseKey_ >= 0) { emit keyReleased(mouseKey_); mouseKey_ = -1; }
}

void CalculatorWidget::mouseMoveEvent(QMouseEvent *e) {
    KeyPart part = KeyPart::Face;
    int c = keyAt(e->position(), &part);
    if (c != hoverCode_ || part != hoverPart_) { hoverCode_ = c; hoverPart_ = part; update(); }
    setCursor((c < 0 && badgeContains(e->position())) ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

bool CalculatorWidget::event(QEvent *e) {
    if (e->type() == QEvent::ToolTip) {
        auto *h = static_cast<QHelpEvent *>(e);
        if (!showKeyHelp_) { QToolTip::hideText(); e->ignore(); return true; }
        KeyPart part;
        int c = keyAt(h->pos(), &part);
        if (c >= 0) QToolTip::showText(h->globalPos(), helpFor(c, part), this);
        else QToolTip::hideText();
        return true;
    }
    return QWidget::event(e);
}

bool CalculatorWidget::handleKey(QKeyEvent *e) {
    if (!keysEnabled_) return false;
    const bool down = e->type() == QEvent::KeyPress;
    switch (e->key()) {
    case Qt::Key_Shift: router_.modifier(HardwareKeyRouter::ShiftKey, down); return false;
    case Qt::Key_Alt: router_.modifier(HardwareKeyRouter::AltKey, down); return false;
    default: break;
    }
    if (e->modifiers() & Qt::ControlModifier) return false;       // menu shortcuts
    const int id = e->nativeScanCode() ? int(e->nativeScanCode()) : e->key();
    if (!down) return router_.keyUp(id);
    Shortcut s;
    if (!shortcutFromEvent(e, &s)) return false;
    return router_.keyDown(id, s, e->isAutoRepeat());
}

}  // namespace vc
