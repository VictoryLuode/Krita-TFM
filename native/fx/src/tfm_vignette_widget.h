#pragma once

#include <kis_config_widget.h>
#include <QHash>

class TfmDragSpinBox;
class QCheckBox;
class TfmCenterPad;

class VignetteConfigurationWidget final : public KisConfigWidget
{
    Q_OBJECT
public:
    explicit VignetteConfigurationWidget(const QString &id, QWidget *parent = nullptr,
                                         QSize imageSize = {});
    KisPropertiesConfigurationSP configuration() const override;
    void setConfiguration(const KisPropertiesConfigurationSP) override;
private:
    QString m_id;
    QHash<QString, TfmDragSpinBox *> m_boxes;
    QCheckBox *m_linkScale;
    TfmCenterPad *m_center;
    double m_scaleRatio = 1.0;
    void setCenter(QPointF offset);
    void updateScaleRatio();
};
