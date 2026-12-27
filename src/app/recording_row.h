#ifndef MVP_APP_RECORDING_ROW_H_
#define MVP_APP_RECORDING_ROW_H_

#include <QString>
#include <QWidget>

class QFileInfo;
class QLabel;
class ThumbnailButton;
struct MediaPreview;

/// One finished recording in the list: picture, name, when and how large,
/// and buttons to play it or show it in its folder.
class RecordingRow : public QWidget {
    Q_OBJECT

  public:
    explicit RecordingRow(const QFileInfo& file, QWidget* parent = nullptr);

    void SetPreview(const MediaPreview& preview);

  signals:
    /// The picture, the play button or a double click anywhere.
    void PlayRequested();
    void RevealRequested();

  protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

  private:
    ThumbnailButton* thumbnail_;
    QLabel* details_label_;
    QString details_;  // Without what the preview adds
};

#endif  // MVP_APP_RECORDING_ROW_H_
