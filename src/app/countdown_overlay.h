#ifndef MVP_APP_COUNTDOWN_OVERLAY_H_
#define MVP_APP_COUNTDOWN_OVERLAY_H_

#include <QString>
#include <QWidget>

class QPainter;
class QScreen;
class QTimer;

/// "3, 2, 1" in the middle of a screen before a recording starts, so the
/// user can get ready; "..." while the devices take longer than that.
/// Click-through and excluded from capture.
class CountdownOverlay : public QWidget {
    Q_OBJECT

  public:
    CountdownOverlay();

    void Start(QScreen* screen, int seconds);
    /// Shows that the recording is about to begin, until Cancel().
    void ShowWaiting(QScreen* screen);
    /// A line below the number, e.g. a warning, until Cancel().
    void SetNotice(const QString& text);
    void Cancel();

  signals:
    void Finished();

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    void Appear(QScreen* screen);
    void Tick();
    void PaintNotice(QPainter* painter) const;

    QTimer* timer_{nullptr};
    int remaining_{0};  // Seconds; 0 while waiting
    QString notice_;
};

#endif  // MVP_APP_COUNTDOWN_OVERLAY_H_
