#ifndef MVP_APP_SETTING_ROW_H_
#define MVP_APP_SETTING_ROW_H_

#include <QString>
#include <QWidget>

class QAbstractButton;
class QLabel;

/// One setting: title and optional note on the left, control on the right.
/// A click anywhere in the row operates a check box control (or whatever
/// SetClickTarget() says), and the title grays out together with the control.
class SettingRow : public QWidget {
    Q_OBJECT

  public:
    SettingRow(const QString& title, const QString& note, QWidget* control, QWidget* parent = nullptr);

    void SetNote(const QString& note);
    QLabel* note_label() const { return note_label_; }
    void SetClickTarget(QAbstractButton* target) { click_target_ = target; }

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

  private:
    QLabel* title_label_;
    QLabel* note_label_;
    QWidget* control_;
    QAbstractButton* click_target_;
};

#endif  // MVP_APP_SETTING_ROW_H_
