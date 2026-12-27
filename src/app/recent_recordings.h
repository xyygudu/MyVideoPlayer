#ifndef MVP_APP_RECENT_RECORDINGS_H_
#define MVP_APP_RECENT_RECORDINGS_H_

#include <QDateTime>
#include <QFileInfoList>
#include <QHash>
#include <QSet>
#include <QString>
#include <QWidget>

#include "media_preview_loader.h"

class Card;
class QVBoxLayout;
class RecordingRow;

/// "最近录制": the newest recordings that still exist, newest first. Shows a
/// few until asked for all. The list persists through QSettings
/// ("recorder/recent"); pictures load in the background.
class RecentRecordings : public QWidget {
    Q_OBJECT

  public:
    explicit RecentRecordings(QWidget* parent = nullptr);

    void Add(const QString& path);
    /// Reads the list again and drops files that are gone.
    void Refresh();

  signals:
    void PlayRequested(const QString& path);

  private:
    struct CachedPreview {
        QDateTime modified;  // Of the file the preview was read from
        MediaPreview preview;
    };

    void AddRow(const QFileInfo& file);
    void AddExpander(int count);
    void ShowPreview(const QString& path, const MediaPreview& preview);

    QVBoxLayout* body_{nullptr};
    Card* card_{nullptr};
    bool expanded_{false};
    QHash<QString, RecordingRow*> rows_;
    QHash<QString, CachedPreview> previews_;
    QSet<QString> loading_;
    MediaPreviewLoader loader_;
};

#endif  // MVP_APP_RECENT_RECORDINGS_H_
