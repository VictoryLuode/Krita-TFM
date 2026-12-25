#pragma once

#include <QDoubleSpinBox>
#include <QPoint>

class QEvent;
class QAction;
/// QDoubleSpinBox that also supports Blender-style horizontal dragging.
/// A click still enters the normal editable field; dragging starts only after
/// the pointer moves a few pixels, so direct typing is not stolen.
class TfmDragSpinBox final : public QDoubleSpinBox
{
    Q_OBJECT
public:
    explicit TfmDragSpinBox(QWidget *parent = nullptr);

    void refreshValueBar();
    void addResetAction(double defaultValue, const QString &label);
protected:
    void contextMenuEvent(QContextMenuEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void updateValueBar();
    QAction *m_resetAction = nullptr;

    bool m_pressed = false;
    bool m_dragging = false;
    QPoint m_pressPosition;
    double m_pressValue = 0.0;
};
