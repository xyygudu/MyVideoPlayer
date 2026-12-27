#include "effect_panel.h"

#include <algorithm>
#include <cmath>

#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>

#include "app_theme.h"
#include "card.h"
#include "mvp/media_player.h"
#include "param_slider.h"
#include "setting_row.h"
#include "shared_ui.h"
#include "toggle_switch.h"

namespace {

// Resolution of the slider used for kFloat/kInt params (QSlider is
// integer-only; params are mapped onto [0, kSliderSteps] and back).
constexpr int kSliderSteps = 1000;
constexpr int kPadding = 14;  // Inside the cards; the panel is narrow

float ParamFloat(const mvp::EffectParamValue& v) {
    if (std::holds_alternative<float>(v)) return std::get<float>(v);
    if (std::holds_alternative<int>(v)) return static_cast<float>(std::get<int>(v));
    return 0.0f;
}

int ToSliderPos(float value, float min_v, float max_v) {
    if (max_v <= min_v) return 0;
    float t = (value - min_v) / (max_v - min_v);
    return static_cast<int>(std::clamp(t, 0.0f, 1.0f) * kSliderSteps + 0.5f);
}

float FromSliderPos(int pos, float min_v, float max_v) {
    float t = static_cast<float>(pos) / static_cast<float>(kSliderSteps);
    return min_v + t * (max_v - min_v);
}

QString NumberText(float value, bool is_int) { return QString::number(value, 'f', is_int ? 0 : 2); }

// Underlined text tabs on top of shared_ui::FormStyleSheet().
QString PanelStyleSheet() {
    return QStringLiteral(R"(
QTabWidget::pane { border: none; border-top: 1px solid %1; }
QTabBar::tab {
    background: transparent;
    border: none;
    border-bottom: 2px solid transparent;
    margin-left: 12px;
    padding: 9px 4px 8px 4px;
    font-size: 13px;
    color: %2;
}
QTabBar::tab:selected { color: %3; border-bottom-color: %3; }
)")
        .arg(ui_theme::kBorder.name(), ui_theme::kTextSecondary.name(), ui_theme::kAccent.name());
}

}  // namespace

EffectPanel::EffectPanel(QWidget* parent) : QWidget(parent) {
    setMinimumWidth(240);
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, ui_theme::kBgNav);
    setPalette(pal);
    setStyleSheet(shared_ui::FormStyleSheet() + PanelStyleSheet());

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    tab_widget_ = new QTabWidget(this);
    tab_widget_->setDocumentMode(true);
    tab_widget_->tabBar()->setDrawBase(false);
    outer->addWidget(tab_widget_);

    effects_tab_ = new QWidget(tab_widget_);
    effects_tab_->setPalette(pal);
    effects_layout_ = new QVBoxLayout(effects_tab_);
    effects_layout_->setContentsMargins(12, 12, 12, 12);
    effects_layout_->setSpacing(12);
    auto* scroll = new QScrollArea(tab_widget_);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(effects_tab_);
    tab_widget_->addTab(scroll, QStringLiteral("特效"));
    RebuildEffectsTab();
}

void EffectPanel::RefreshFromPlayer(mvp::MediaPlayer* player) {
    player_ = player;
    RebuildEffectsTab();
}

void EffectPanel::RebuildEffectsTab() {
    while (effects_layout_->count() > 0) {
        QLayoutItem* item = effects_layout_->takeAt(0);
        delete item->widget();
        delete item;
    }

    const std::vector<mvp::EffectInfo> effects = player_ ? player_->EffectInfos() : std::vector<mvp::EffectInfo>();
    if (effects.empty()) {
        auto* hint = new QLabel(QStringLiteral("打开视频后，可以在这里调整画面特效"), effects_tab_);
        hint->setObjectName(QStringLiteral("RowNote"));
        hint->setAlignment(Qt::AlignCenter);
        hint->setWordWrap(true);
        effects_layout_->addWidget(hint, 1);
        return;
    }
    for (const mvp::EffectInfo& info : effects) {
        effects_layout_->addWidget(BuildEffectCard(info));
    }
    effects_layout_->addStretch(1);
}

QWidget* EffectPanel::BuildEffectCard(const mvp::EffectInfo& info) {
    auto* card = new Card(effects_tab_);
    auto* params = new QWidget(card);
    auto* column = new QVBoxLayout(params);
    column->setContentsMargins(kPadding, 12, kPadding, 14);
    column->setSpacing(12);
    for (const mvp::EffectParam& param : info.params) {
        column->addWidget(BuildControlForParam(info.effect_id, param, params));
    }
    card->AddRow(BuildEffectHeader(info, params, card));
    card->AddRow(params);
    shared_ui::GuardWheel(card);
    return card;
}

QWidget* EffectPanel::BuildEffectHeader(const mvp::EffectInfo& info, QWidget* params, QWidget* parent) {
    auto* header = new QWidget(parent);
    auto* title = new QLabel(QString::fromStdString(info.display_name), header);
    title->setObjectName(QStringLiteral("SectionHeader"));
    auto* reset_button = new QPushButton(QStringLiteral("重置"), header);
    reset_button->setObjectName(QStringLiteral("LinkButton"));
    reset_button->setToolTip(QStringLiteral("恢复默认参数"));
    reset_button->setCursor(Qt::PointingHandCursor);
    auto* enabled_box = new ToggleSwitch(header);
    enabled_box->setAccessibleName(title->text());
    enabled_box->setChecked(info.enabled);
    reset_button->setEnabled(info.enabled);
    params->setEnabled(info.enabled);

    const std::string effect_id = info.effect_id;
    connect(enabled_box, &QCheckBox::toggled, this, [this, effect_id, reset_button, params](bool checked) {
        reset_button->setEnabled(checked);
        params->setEnabled(checked);
        if (player_) player_->SetEffectEnabled(effect_id, checked);
    });
    connect(reset_button, &QPushButton::clicked, this, [this, effect_id] {
        if (!player_) return;
        player_->ResetEffectParams(effect_id);
        // The button belongs to the controls being rebuilt: rebuild once this slot has returned.
        QMetaObject::invokeMethod(this, &EffectPanel::RebuildEffectsTab, Qt::QueuedConnection);
    });

    auto* row = new QHBoxLayout(header);
    row->setContentsMargins(kPadding, 10, kPadding, 10);
    row->setSpacing(8);
    row->addWidget(title, 1);
    row->addWidget(reset_button);
    row->addWidget(enabled_box);
    return header;
}

QWidget* EffectPanel::BuildControlForParam(const std::string& effect_id, const mvp::EffectParam& param,
                                           QWidget* parent) {
    const std::string id = param.id;
    QWidget* control = nullptr;
    switch (param.type) {
        case mvp::EffectParamType::kBool: {
            auto* box = new ToggleSwitch(parent);
            box->setChecked(std::get<bool>(param.value));
            connect(box, &QCheckBox::toggled, this, [this, effect_id, id](bool checked) {
                if (player_) player_->SetEffectParam(effect_id, id, mvp::EffectParamValue(checked));
            });
            control = box;
            break;
        }
        case mvp::EffectParamType::kEnum: {
            auto* combo = new QComboBox(parent);
            for (const std::string& label : param.enum_labels) {
                combo->addItem(QString::fromStdString(label));
            }
            combo->setCurrentIndex(std::get<int>(param.value));
            connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                    [this, effect_id, id](int index) {
                        if (player_) player_->SetEffectParam(effect_id, id, mvp::EffectParamValue(index));
                    });
            control = combo;
            break;
        }
        case mvp::EffectParamType::kInt:
        case mvp::EffectParamType::kFloat:
        default:
            return BuildSliderControl(effect_id, param, parent);
    }
    auto* row = new SettingRow(QString::fromStdString(param.display_name), QString(), control, parent);
    row->layout()->setContentsMargins(0, 0, 0, 0);
    return row;
}

QWidget* EffectPanel::BuildSliderControl(const std::string& effect_id, const mvp::EffectParam& param,
                                         QWidget* parent) {
    const float min_v = ParamFloat(param.min_value);
    const float max_v = ParamFloat(param.max_value);
    const float value = ParamFloat(param.value);
    const float default_v = ParamFloat(param.default_value);
    const int neutral = ToSliderPos(default_v, min_v, max_v);
    const bool is_int = (param.type == mvp::EffectParamType::kInt);

    auto* container = new QWidget(parent);
    auto* name_label = new QLabel(QString::fromStdString(param.display_name), container);
    name_label->setObjectName(QStringLiteral("RowTitle"));
    auto* value_label = new QLabel(NumberText(value, is_int), container);
    value_label->setObjectName(QStringLiteral("RowNote"));
    auto* slider = new ParamSlider(kSliderSteps, neutral, container);
    slider->setAccessibleName(name_label->text());
    slider->setToolTip(QStringLiteral("双击恢复默认"));
    slider->setValue(ToSliderPos(value, min_v, max_v));

    auto* grid = new QGridLayout(container);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setVerticalSpacing(4);
    grid->addWidget(name_label, 0, 0);
    grid->addWidget(value_label, 0, 1, Qt::AlignRight | Qt::AlignVCenter);
    grid->addWidget(slider, 1, 0, 1, 2);

    const std::string id = param.id;
    connect(slider, &QSlider::valueChanged, this,
            [this, effect_id, id, min_v, max_v, default_v, neutral, value_label, is_int](int pos) {
                // The steps rarely hit the default exactly, and only the exact value leaves the picture untouched.
                float v = pos == neutral ? default_v : FromSliderPos(pos, min_v, max_v);
                if (is_int) v = std::round(v);
                value_label->setText(NumberText(v, is_int));
                if (!player_) return;
                player_->SetEffectParam(effect_id, id,
                                        is_int ? mvp::EffectParamValue(static_cast<int>(v)) : mvp::EffectParamValue(v));
            });
    return container;
}
