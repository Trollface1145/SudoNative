#pragma once

#include <QWidget>

#include "Core/Personalization.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSlider;

namespace Sn {

// 个性化：自定义背景（图片 / GIF 动图）、自定义主题色、顶栏自定义控件、窗口蒙板。
// 所有改动即时保存并即时生效，没有"应用/取消"两段式——外观类设置试错成本要低。
class PersonalizePage : public QWidget
{
    Q_OBJECT

public:
    explicit PersonalizePage(QWidget* parent = nullptr);

    PersonalizeConfig currentConfig() const { return m_config; }

    // 供冒烟测试/外部调用：与界面上的操作等价
    void applyAccentHex(const QString& hex);
    void resetAccent();
    void setBackdropImage(const QString& path, bool enable);
    void clearBackdrop();
    void setMaskStrength(int strength, bool enable);
    void setActiveChips(const QStringList& ids);
    QStringList availableChips() const;
    QStringList activeChips() const;
    void resetAll();
    // 语言切换后重刷清单项与色条文案（其余静态文案由 Language::applyTo 统一处理）
    void applyLanguage();

signals:
    void appearanceChanged();
    void quickChipsChanged();
    void userMessage(const QString& message);

private:
    void buildUi();
    QWidget* buildBackdropGroup(QWidget* parent);
    QWidget* buildAccentGroup(QWidget* parent);
    QWidget* buildChipsGroup(QWidget* parent);
    QWidget* buildMaskGroup(QWidget* parent);

    void refreshBackdropUi();
    void refreshAccentUi();
    void refreshChipsUi();
    void refreshMaskUi();
    void refreshPreview();
    void pushBackdrop();
    void pushAccent();
    void pushChips();
    void pushMask();
    void chooseImage();
    void chooseCustomColor();

    PersonalizeConfig m_config;
    bool m_loading = false;

    QCheckBox* m_bgEnable = nullptr;
    QLineEdit* m_bgPath = nullptr;
    QPushButton* m_bgBrowse = nullptr;
    QPushButton* m_bgClear = nullptr;
    QComboBox* m_bgFit = nullptr;
    QSlider* m_bgBlur = nullptr;
    QLabel* m_bgBlurValue = nullptr;
    QSlider* m_bgOpacity = nullptr;
    QLabel* m_bgOpacityValue = nullptr;
    QComboBox* m_bgScrimColor = nullptr;
    QSlider* m_bgScrim = nullptr;
    QLabel* m_bgScrimValue = nullptr;
    QLabel* m_bgPreview = nullptr;

    QWidget* m_swatchRow = nullptr;
    QList<QPushButton*> m_swatches;
    QLabel* m_accentInfo = nullptr;
    QLabel* m_accentStrip = nullptr;

    QListWidget* m_chipList = nullptr;

    QCheckBox* m_maskEnable = nullptr;
    QComboBox* m_maskColor = nullptr;
    QSlider* m_maskStrength = nullptr;
    QLabel* m_maskValue = nullptr;
};

} // namespace Sn
