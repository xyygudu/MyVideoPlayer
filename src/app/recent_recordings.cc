#include "recent_recordings.h"

#include <QFileInfo>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

#include "card.h"
#include "form_layout.h"
#include "recording_row.h"
#include "shared_ui.h"

namespace {

constexpr char kKey[] = "recorder/recent";
constexpr int kMaxRecent = 10;
constexpr int kCollapsedRows = 4;
constexpr int kPictureWidth = 256;

QFileInfoList ExistingRecordings() {
    QFileInfoList files;
    for (const QString& path : QSettings().value(kKey).toStringList()) {
        const QFileInfo file(path);
        if (file.exists()) {
            files.append(file);
        }
    }
    return files;
}

QWidget* MakeEmptyHint(QWidget* parent) {
    auto* hint = new QWidget(parent);
    auto* icon = new QLabel(hint);
    icon->setPixmap(shared_ui::LoadSvgIcon(QStringLiteral(":/icons/video_file.svg"), ui_theme::kSwitchOff)
                        .pixmap(32, 32));
    icon->setAlignment(Qt::AlignCenter);
    auto* text = new QLabel(QStringLiteral("还没有录制，完成后会显示在这里"), hint);
    text->setObjectName(QStringLiteral("RowNote"));
    text->setAlignment(Qt::AlignCenter);
    auto* layout = new QVBoxLayout(hint);
    layout->setContentsMargins(0, 26, 0, 26);
    layout->setSpacing(8);
    layout->addWidget(icon);
    layout->addWidget(text);
    return hint;
}

}  // namespace

RecentRecordings::RecentRecordings(QWidget* parent) : QWidget(parent), loader_(kPictureWidth) {
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(form_layout::MakeSection(QStringLiteral("最近录制"), this, &body_));
    connect(&loader_, &MediaPreviewLoader::Loaded, this, &RecentRecordings::ShowPreview);
    Refresh();
}

void RecentRecordings::Add(const QString& path) {
    QSettings settings;
    QStringList recent = settings.value(kKey).toStringList();
    recent.removeAll(path);
    recent.prepend(path);
    while (recent.size() > kMaxRecent) {
        recent.removeLast();
    }
    settings.setValue(kKey, recent);
    Refresh();
}

void RecentRecordings::Refresh() {
    if (card_) {
        // Later: the click being handled may have come from a button in it.
        card_->hide();
        card_->deleteLater();
        body_->removeWidget(card_);
    }
    rows_.clear();
    card_ = new Card(this);
    const QFileInfoList files = ExistingRecordings();
    const int shown = expanded_ ? files.size() : qMin(files.size(), kCollapsedRows);
    for (int i = 0; i < shown; ++i) {
        AddRow(files[i]);
    }
    if (files.isEmpty()) {
        card_->AddRow(MakeEmptyHint(card_));
    } else if (files.size() > kCollapsedRows) {
        AddExpander(files.size());
    }
    body_->addWidget(card_);
}

void RecentRecordings::AddRow(const QFileInfo& file) {
    const QString path = file.filePath();
    auto* row = new RecordingRow(file, card_);
    connect(row, &RecordingRow::PlayRequested, this, [this, path] { emit PlayRequested(path); });
    connect(row, &RecordingRow::RevealRequested, this, [path] { shared_ui::RevealInFolder(path); });
    rows_.insert(path, row);
    card_->AddRow(row);

    const auto cached = previews_.constFind(path);
    if (cached != previews_.constEnd() && cached->modified == file.lastModified()) {
        row->SetPreview(cached->preview);
    } else if (!loading_.contains(path)) {
        loading_.insert(path);
        loader_.Load(path);
    }
}

void RecentRecordings::AddExpander(int count) {
    auto* button = new QPushButton(
        expanded_ ? QStringLiteral("收起") : QStringLiteral("显示全部 %1 个").arg(count), card_);
    button->setObjectName(QStringLiteral("LinkButton"));
    button->setCursor(Qt::PointingHandCursor);
    connect(button, &QPushButton::clicked, this, [this] {
        expanded_ = !expanded_;
        Refresh();
    });
    auto* row = new QWidget(card_);
    auto* layout = new QVBoxLayout(row);
    layout->setContentsMargins(0, 6, 0, 6);
    layout->addWidget(button, 0, Qt::AlignCenter);
    card_->AddRow(row);
}

void RecentRecordings::ShowPreview(const QString& path, const MediaPreview& preview) {
    loading_.remove(path);
    previews_.insert(path, {QFileInfo(path).lastModified(), preview});
    if (RecordingRow* row = rows_.value(path)) {
        row->SetPreview(preview);
    }
}
