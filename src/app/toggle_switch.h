#ifndef MVP_APP_TOGGLE_SWITCH_H_
#define MVP_APP_TOGGLE_SWITCH_H_

#include <QCheckBox>

class QVariantAnimation;

/// Check box drawn as a sliding switch, for settings that apply at once. It
/// shows no text; the row around it names the setting (see SettingRow).
class ToggleSwitch : public QCheckBox {
    Q_OBJECT

  public:
    explicit ToggleSwitch(QWidget* parent = nullptr);

  protected:
    void paintEvent(QPaintEvent* event) override;
    bool hitButton(const QPoint& pos) const override;
    // Together these see every state change, even with signals blocked.
    void checkStateSet() override;
    void nextCheckState() override;

  private:
    void MoveKnob();

    QVariantAnimation* knob_;  // 0 = off, 1 = on
};

#endif  // MVP_APP_TOGGLE_SWITCH_H_
