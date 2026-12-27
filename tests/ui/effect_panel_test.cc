#include <QApplication>
#include <QCheckBox>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QTest>
#include <memory>
#include <string>

#include "effect_panel.h"
#include "mvp/media_player.h"

namespace {

template <typename Control>
Control* Find(const EffectPanel& panel, const char* name) {
    for (auto* control : panel.findChildren<Control*>()) {
        if (control->accessibleName() == QString::fromUtf8(name)) return control;
    }
    return nullptr;
}

mvp::EffectInfo Effect(const mvp::MediaPlayer& player, const std::string& id) {
    for (const mvp::EffectInfo& info : player.EffectInfos()) {
        if (info.effect_id == id) return info;
    }
    return {};
}

mvp::EffectParamValue Param(const mvp::MediaPlayer& player, const std::string& effect, const std::string& id) {
    for (const mvp::EffectParam& param : Effect(player, effect).params) {
        if (param.id == id) return param.value;
    }
    return {};
}

}  // namespace

class EffectPanelTest : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        QVERIFY(player_.Open(MVP_TEST_MEDIA_DIR "/color_bt709_tv.mp4"));
        panel_ = std::make_unique<EffectPanel>();
        panel_->resize(280, 660);
        panel_->show();
    }

    void cleanup() {
        panel_.reset();
        player_.Close();
    }

    void showsHintUntilASourceIsOpen() {
        QVERIFY(panel_->findChildren<QCheckBox*>().isEmpty());
        QVERIFY(panel_->findChild<QLabel*>(QStringLiteral("RowNote"))->isVisible());
        panel_->RefreshFromPlayer(&player_);
        QVERIFY(Find<QCheckBox>(*panel_, "画面变换")->isChecked());
        player_.Close();
        panel_->RefreshFromPlayer(&player_);
        QVERIFY(panel_->findChildren<QCheckBox*>().isEmpty());
    }

    void switchDisablesTheEffectAndItsControls() {
        panel_->RefreshFromPlayer(&player_);
        auto* color = Find<QCheckBox>(*panel_, "颜色调整");
        color->click();
        QVERIFY(!Effect(player_, "color").enabled);
        QVERIFY(!Find<QSlider>(*panel_, "亮度")->isEnabled());
        QVERIFY(Find<QSlider>(*panel_, "旋转角度")->isEnabled());
        color->click();
        QVERIFY(Effect(player_, "color").enabled);
        QVERIFY(Find<QSlider>(*panel_, "亮度")->isEnabled());
    }

    void clickingARowOrItsSwitchTogglesOnce() {
        panel_->RefreshFromPlayer(&player_);
        auto* flip = Find<QCheckBox>(*panel_, "水平翻转");
        QTest::mouseClick(flip->parentWidget(), Qt::LeftButton, {}, QPoint(5, 5));
        QCOMPARE(std::get<bool>(Param(player_, "transform", "flip_h")), true);
        QTest::mouseClick(flip, Qt::LeftButton);
        QCOMPARE(std::get<bool>(Param(player_, "transform", "flip_h")), false);
    }

    // 1.0 lies between two steps of the scale slider.
    void doubleClickRestoresTheExactDefault() {
        panel_->RefreshFromPlayer(&player_);
        auto* scale = Find<QSlider>(*panel_, "水平缩放");
        scale->setValue(700);
        QVERIFY(std::get<float>(Param(player_, "transform", "scale_x")) > 3.0f);
        QTest::mouseDClick(scale, Qt::LeftButton);
        QCOMPARE(std::get<float>(Param(player_, "transform", "scale_x")), 1.0f);
    }

    void resetRebuildsTheControls() {
        panel_->RefreshFromPlayer(&player_);
        const int neutral = Find<QSlider>(*panel_, "亮度")->value();
        Find<QSlider>(*panel_, "亮度")->setValue(900);
        const auto buttons = panel_->findChildren<QPushButton*>();
        QCOMPARE(buttons.size(), 2);
        buttons.last()->click();
        QCOMPARE(std::get<float>(Param(player_, "color", "brightness")), 0.0f);
        QTRY_COMPARE(Find<QSlider>(*panel_, "亮度")->value(), neutral);
    }

  private:
    mvp::MediaPlayer player_;
    std::unique_ptr<EffectPanel> panel_;
};

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    EffectPanelTest tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "effect_panel_test.moc"
