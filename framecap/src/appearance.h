#pragma once
#include "appearance_clock.h"
#include <QDialog>
#include <QColor>
#include <QComboBox>
#include <QElapsedTimer>
#include <QIcon>
#include <QTimer>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QToolButton>

class QPainter;

namespace Appearance {
namespace Design {
inline constexpr char toolbarDarkInk[] = "#1D1D1F";
inline constexpr char toolbarLightInk[] = "#ffffff";
inline constexpr char darkInputFace[] = "rgba(0,0,0,38)";
inline constexpr char darkInputEdge[] = "transparent";
inline constexpr char ink[] = "#1D1D1F";
inline constexpr char secondaryInk[] = "#626268";
inline constexpr char disabledMenuInk[] = "#383c40";
inline constexpr char disabledButtonInk[] = "#74787b";
inline constexpr char accent[] = "#3291FF";
inline constexpr char accentShade[] = "#2474D6";
inline constexpr char focus[] = "#0074F1";
inline constexpr char outline[] = "#B9CEE5";
inline constexpr char separator[] = "rgba(45,78,112,38)";
inline constexpr char scrollThumb[] = "rgba(47,77,111,84)";
inline constexpr char panel[] = "#F2F2F4";
inline constexpr char controlPanel[] = "#FAFAFC";
inline constexpr char selectionFill[] = "#CFE7FF";
inline constexpr char rowHover[] = "#E6F3FF";
inline constexpr char listFace[] = "rgba(133,133,146,17)";
inline constexpr char listEdge[] = "transparent";
inline constexpr char listHover[] = "rgba(255,255,255,117)";
inline constexpr char listSelection[] = "rgba(12,105,241,35)";
inline constexpr char contrastEdge[] = "#282b2e";
inline constexpr char warning[] = "#D42A42";
inline constexpr char warningShade[] = "#AD1030";
inline constexpr char recordBadge[] = "#FFE8EC";
inline constexpr char recordEdge[] = "transparent";
inline constexpr char annotationRed[] = "#ff453a";
inline constexpr char annotationBlue[] = "#007aff";
inline constexpr char annotationGreen[] = "#30a46c";
inline constexpr char annotationYellow[] = "#ffcc00";
inline constexpr char annotationWhite[] = "#ffffff";
inline constexpr char annotationDark[] = "#1c2635";
inline constexpr char swatchEdge[] = "#aaafb2";
inline constexpr char pinWorkspace[] = "#101E32";
inline constexpr char pinWorkspaceEdge[] = "#334F6E";
inline constexpr char selectionFocus[] = "#4EBAFF";
inline constexpr char selectionStroke[] = "#075CCA";
inline constexpr char selectionHandle[] = "#FFFFFF";
inline constexpr char actionConfirm[] = "#0069DE";
inline constexpr char controlHover[] = "rgba(255,255,255,110)";
inline constexpr char inputFace[] = "rgba(255,255,255,117)";
inline constexpr char inputEdge[] = "rgba(50,50,54,26)";
} // namespace Design

inline constexpr int radius = 28, inset = 9, controlRadius = 15;
inline constexpr int menuInset = 8, menuSelectionRadius = radius - menuInset;
inline constexpr int glassSamplePadding = 24;
struct Options {
    bool reducedMotion = false, reducedTransparency = false, highContrast = false;
    double motion = 1, transparency = 1;
};
Options options();
void setOptions(Options value);
void refreshSystemOptions();
QString styleSheet();
void polish(QWidget *widget);
void roundWindow(QWidget *widget);
enum class Glass { Clear, Accent, Danger, Dark };
enum class Rim { Button, Selection, Window };
void drawGlass(QPainter &p, const QRectF &rect, double radius, Glass material, double light = 0,
               QPointF lightPoint = {0.32, 0.12}, Rim rim = Rim::Button, double spread = 1);
void drawToolbarShadow(QPainter &painter, const QRect &bounds, const QRect &selection);
QImage refractBackdrop(const QImage &image, const QRect &content, QSize logicalSize,
                       double cornerRadius, Glass material, bool *hardware = nullptr);
QIcon icon(const QString &name, QColor color = QColor(Appearance::Design::ink));
namespace Motion {
struct SpringProfile {
    double response;
    double damping;
};
// Response in seconds. Entrances settle quietly, while pressing retains a small overshoot.
inline constexpr SpringProfile entrance{0.32, 0.86};
inline constexpr SpringProfile press{6.2831853 / 16., .60};
inline constexpr SpringProfile hoverX{6.2831853 / 17., .42};
inline constexpr SpringProfile hoverY{6.2831853 / 12., .34};
// Selection travels with continuous velocity. Menu and button tracking can be tuned independently.
inline constexpr SpringProfile toolbarLens{0.34, 0.72};
inline constexpr SpringProfile menuLens{0.29, 0.90};
inline constexpr SpringProfile selectLens{0.20, 0.84};
inline constexpr SpringProfile selectOpen{0.295, 0.80};
inline constexpr SpringProfile buttonSelection{0.30, 0.90};
// Hover and pointer tracking should settle without a visible second bounce.
inline constexpr SpringProfile hover{0.29, 0.66};

inline constexpr SpringProfile drag{0.32, 0.90};
inline constexpr SpringProfile chevron{0.30, 0.90};
} // namespace Motion
} // namespace Appearance
struct SpringValue {
    double value = 0, velocity = 0, target = 1;
    void advance(double dt,
                 Appearance::Motion::SpringProfile profile = Appearance::Motion::entrance);
    bool settled() const;
};
// Bounded functional surfaces only; content and image pixels stay opaque.
// Native Qt software paint is measured separately from the DWM compositor.
class GlassSurface : public QWidget {
    Q_OBJECT
  public:
    explicit GlassSurface(QWidget *parent = nullptr);
    void reveal();
    void setBackdrop(const QImage &image, const QRect &content = {});

  protected:
    void paintEvent(QPaintEvent *) override;
    virtual void backdropInkChanged(bool light);
    const QImage &glassFace() const {
        return glassFace_;
    }

  private:
    SpringValue spring_;
    Appearance::FrameTrack timer_;
    QImage backdrop_;
    QRect backdropContent_;
    QImage glassFace_;
    void updateGlassFace();
    void finishReveal();
    void hideEvent(QHideEvent *) override;
};
class RoundedDialog : public QDialog {
    Q_OBJECT
  public:
    explicit RoundedDialog(QWidget *parent = nullptr);

  protected:
    void showEvent(QShowEvent *) override;
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
};
// One antialiased outer radius; rows and hit targets share QMenu geometry.
class SurfaceMenu : public QMenu {
    Q_OBJECT
  public:
    explicit SurfaceMenu(QWidget *parent = nullptr);
    QSize sizeHint() const override;

  protected:
    void paintEvent(QPaintEvent *) override;
    void hideEvent(QHideEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void keyPressEvent(QKeyEvent *) override;

  private:
    void syncSelection();
    QRectF selectionGeometry() const;
    void paintItem(QPainter &, QAction *, const QRect &);
    QImage rowLens_;
    QRect sampledRow_;
    qint64 rowSource_ = 0;
    SpringValue selectionTop_{0, 0, 0}, selectionHeight_{0, 0, 0}, selectionOpacity_{0, 0, 0};
    QRect selectionRect_;
    Appearance::FrameTrack selectionTimer_;
};
class GlassComboBox : public QComboBox {
  public:
    explicit GlassComboBox(QWidget *parent = nullptr);
    void showPopup() override;
    void hidePopup() override;

  protected:
    void paintEvent(QPaintEvent *) override;

  private:
    void openChevron(bool open);
    QPointer<SurfaceMenu> popup_;
    bool opensAbove_ = false;
    SpringValue chevron_{0, 0, 0};
    Appearance::FrameTrack timer_;
};
class ButtonMotion;
class ActionButton : public QPushButton {
  public:
    explicit ActionButton(QWidget *parent = nullptr);
    explicit ActionButton(const QString &text, QWidget *parent = nullptr);

  protected:
    void paintEvent(QPaintEvent *) override;

  private:
    ButtonMotion *motion_;
};
class ActionToolButton : public QToolButton {
  public:
    explicit ActionToolButton(QWidget *parent = nullptr);

  protected:
    void paintEvent(QPaintEvent *) override;

  private:
    ButtonMotion *motion_;
};
