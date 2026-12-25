#include "tfm_vignette_widget.h"
#include "tfm_drag_spinbox.h"

#include <QCheckBox>
#include <QFormLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <algorithm>
#include <functional>
#include <filter/kis_filter_configuration.h>
#include <KisGlobalResourcesInterface.h>
#include <klocalizedstring.h>

#include "tfm_center_pad.h"

VignetteConfigurationWidget::VignetteConfigurationWidget(const QString &id, QWidget *parent, QSize imageSize)
    : KisConfigWidget(parent), m_id(id)
{
    auto *layout = new QFormLayout(this);
    auto makeBox = [&](const QString &key, const QString &label, double min, double max, double value, double step, int decimals = 3) {
        auto *box = new TfmDragSpinBox(this);
        box->setObjectName(key);
        box->setAccessibleName(label);
        box->setDecimals(decimals);
        box->setRange(min, max);
        box->setSingleStep(step);
        box->setValue(value);
        box->refreshValueBar();
        box->setKeyboardTracking(false);
        m_boxes.insert(key, box);
        return box;
    };
    auto pairRow = [this, layout](const QString &label, QWidget *x, QWidget *y) {
        auto *row = new QHBoxLayout;
        row->addWidget(new QLabel(i18n("X"), this));
        row->addWidget(x, 1);
        row->addWidget(new QLabel(i18n("Y"), this));
        row->addWidget(y, 1);
        layout->addRow(label, row);
    };
    const auto changed = QOverload<double>::of(&QDoubleSpinBox::valueChanged);
    auto addSingle = [&](const QString &key, const QString &label, double min, double max, double value, double step) {
        auto *box = makeBox(key, label, min, max, value, step);
        layout->addRow(label, box);
        connect(box, changed, this, &KisConfigWidget::sigConfigurationItemChanged);
        return box;
    };
    addSingle("factor", i18n("Strength"), 0, 1, 1, 0.01);
    addSingle("feather", i18n("Feather"), 0, 1, 0.4, 0.01);
    addSingle("corner_roundness", i18n("Corner Roundness"), 0, 1, 1, 0.01);

    auto *sx = makeBox("scale_x", i18n("Scale X"), 0.0001, 4, 0.8, 0.01, 4);
    auto *sy = makeBox("scale_y", i18n("Scale Y"), 0.0001, 4, 0.8, 0.01, 4);
    pairRow(i18n("Scale"), sx, sy);
    m_linkScale = new QCheckBox(i18n("Lock aspect ratio"), this);
    m_linkScale->setChecked(true);
    layout->addRow(QString(), m_linkScale);
    connect(m_linkScale, &QCheckBox::toggled, this, &VignetteConfigurationWidget::updateScaleRatio);
    auto linkAxis = [&](TfmDragSpinBox *axis, TfmDragSpinBox *other, bool horizontal) {
        connect(axis, changed, this, [this, axis, other, horizontal](double value) {
            if (m_linkScale->isChecked()) {
                const double ratio = horizontal ? m_scaleRatio : 1.0 / m_scaleRatio;
                const double scaled = std::clamp(value * ratio, other->minimum(), other->maximum());
                const QSignalBlocker blockAxis(axis), blockOther(other);
                other->setValue(scaled);
                axis->setValue(scaled / ratio);
                axis->refreshValueBar();
                other->refreshValueBar();
            }
            emit sigConfigurationItemChanged();
        });
    };
    linkAxis(sx, sy, true);
    linkAxis(sy, sx, false);

    m_center = new TfmCenterPad(imageSize, this, [this](QPointF p) { setCenter(p); });
    auto *centerRow = new QHBoxLayout;
    centerRow->addWidget(m_center, 1);
    auto *reset = new QPushButton(i18n("Recenter"), this);
    reset->setAutoDefault(false);
    centerRow->addWidget(reset);
    layout->addRow(i18n("Center"), centerRow);
    connect(reset, &QPushButton::clicked, this, [this] { setCenter({}); });
    auto *ox = makeBox("offset_x", i18n("Offset X"), -2, 2, 0, 0.01);
    auto *oy = makeBox("offset_y", i18n("Offset Y"), -2, 2, 0, 0.01);
    pairRow(i18n("Offset"), ox, oy);
    for (auto *axis : {ox, oy}) {
        connect(axis, changed, this, [this, ox, oy] {
            m_center->setOffset({ox->value(), oy->value()});
            emit sigConfigurationItemChanged();
        });
    }
    addSingle("angle", i18n("Angle"), -180, 180, 0, 1)->setSuffix(QStringLiteral("°"));
}

void VignetteConfigurationWidget::updateScaleRatio()
{
    m_scaleRatio = m_boxes["scale_y"]->value() / m_boxes["scale_x"]->value();
}

void VignetteConfigurationWidget::setCenter(QPointF offset)
{
    auto *x = m_boxes["offset_x"];
    auto *y = m_boxes["offset_y"];
    const QPointF previous(x->value(), y->value());
    const QSignalBlocker blockX(x), blockY(y);
    x->setValue(offset.x());
    y->setValue(offset.y());
    const QPointF current(x->value(), y->value());
    if (current == previous) return;
    x->refreshValueBar();
    y->refreshValueBar();
    m_center->setOffset(current);
    emit sigConfigurationItemChanged();
}

KisPropertiesConfigurationSP VignetteConfigurationWidget::configuration() const
{
    auto *c = new KisFilterConfiguration(m_id, 1, KisGlobalResourcesInterface::instance());
    for (auto it = m_boxes.cbegin(); it != m_boxes.cend(); ++it) {
        c->setProperty(it.key(), it.value()->value());
    }
    return c;
}

void VignetteConfigurationWidget::setConfiguration(const KisPropertiesConfigurationSP c)
{
    if (!c) return;
    const double factor = c->getDouble("factor", c->getDouble("intensity", 1.0));
    const double feather = c->getDouble("feather", c->getDouble("smoothness", 0.4));
    const double roundness = c->getDouble("corner_roundness", c->getDouble("roundness", 1.0));
    const QHash<QString, double> values = {
        {QStringLiteral("factor"), factor},
        {QStringLiteral("feather"), feather},
        {QStringLiteral("corner_roundness"), roundness},
        {QStringLiteral("scale_x"), c->getDouble("scale_x", 0.8)},
        {QStringLiteral("scale_y"), c->getDouble("scale_y", 0.8)},
        {QStringLiteral("offset_x"), c->getDouble("offset_x", 0.0)},
        {QStringLiteral("offset_y"), c->getDouble("offset_y", 0.0)},
        {QStringLiteral("angle"), c->getDouble("angle", 0.0)},
    };
    for (auto it = m_boxes.begin(); it != m_boxes.end(); ++it) {
        const QSignalBlocker blocker(it.value());
        it.value()->setValue(values.value(it.key(), it.value()->value()));
        it.value()->refreshValueBar();
    }
    updateScaleRatio();
    m_center->setOffset({m_boxes["offset_x"]->value(), m_boxes["offset_y"]->value()});
}

