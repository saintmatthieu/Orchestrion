/*
 * This file is part of Orchestrion.
 *
 * Copyright (C) 2024 Matthieu Hodgkinson
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */
#pragma once

#include "HighlightFader.h"
#include "ILoopBoundariesController.h"
#include "IOrchestrionNotationInteractionProcessor.h"
#include "IScoreTargets.h"
#include "KineticScroller.h"
#include "OrchestrionCommon/OrchestrionIoc.h"
#include "OrchestrionSequencer/IOrchestrion.h"
#include "OrchestrionSequencer/IOrchestrionSequencerConfiguration.h"
#include "OrchestrionSequencer/IStaffModes.h"
#include "OrchestrionSequencer/IVisibleScore.h"
#include "OrchestrionSequencer/OrchestrionTypes.h"
#include "PositionEstimation/PositionEstimator.h"
#include "ReadingFocus.h"
#include "ScoreAnimation/ISegmentRegistry.h"
#include "ScoreFollower.h"
#include "StaffModeSelector.h"
#include "TempoVizModel.h"
#include "TimingFeedbackOverlay.h"
#include <QElapsedTimer>
#include <QImage>
#include <QTimer>
#include <QVariantAnimation>
#include <QVariantList>
#include <actions/iactionsdispatcher.h>
#include <limits>
#include <notation/inotationconfiguration.h>
#include <notation/inotationcontextconfiguration.h>
#include <notationscene/qml/MuseScore/NotationScene/notationpaintview.h>
#include <project/iprojectsession.h>
#include <set>
#include <ui/iuiconfiguration.h>
#include <unordered_map>
#include <vector>

namespace dgk
{
class OrchestrionNotationPaintView : public mu::notation::NotationPaintView,
                                     public ScoreFollower::Canvas
{
  Q_OBJECT
  // Debug tooltip shown when hovering a note (see noteInfoTooltipEnabled).
  // Empty when nothing relevant is hovered, which hides the tooltip.
  Q_PROPERTY(QString hoveredNoteInfo READ hoveredNoteInfo NOTIFY
                 hoveredNoteInfoChanged)
  Q_PROPERTY(QPointF hoveredNoteInfoPos READ hoveredNoteInfoPos NOTIFY
                 hoveredNoteInfoChanged)
  // How the tooltip sits relative to hoveredNoteInfoPos: 0 = below-right of
  // the cursor; 1 / 2 = vertically centred to the left / right of a timing
  // gauge's anchor (beside the onset's noteheads, clear of the coloured
  // copy — left for an early note, right for a late one).
  Q_PROPERTY(int hoveredNoteInfoPlacement READ hoveredNoteInfoPlacement NOTIFY
                 hoveredNoteInfoChanged)
  /**
   * The beats tapped to sync a video with the score, shown as markers above
   * the staves: each a map whose "tick" is where the beat is in the score as
   * written. Empty shows none.
   */
  Q_PROPERTY(QVariantList syncBeats READ syncBeats WRITE setSyncBeats NOTIFY
                 syncBeatsChanged)
  /** The one the video is at, highlighted; -1 if none. */
  Q_PROPERTY(int activeSyncBeat READ activeSyncBeat WRITE setActiveSyncBeat
                 NOTIFY syncBeatsChanged)
  /**
   * Whether the notes played light up: not while the score follows a video
   * by its sync, whose timing is only as close as its anchors (see
   * followSpanFrom).
   */
  Q_PROPERTY(bool highlightNotes READ highlightNotes WRITE setHighlightNotes
                 NOTIFY followSpanChanged)
  /**
   * Where the music is while the score follows a video, as far as its sync
   * tells (see ScoreRecordingsModel::followSpan), shown as a band across the
   * parchment, gliding on between reports; empty for none.
   */
  Q_PROPERTY(QVariantMap followSpan READ followSpan WRITE setFollowSpan NOTIFY
                 followSpanChanged)
  /** Those selected, by index: ringed. */
  Q_PROPERTY(QVariantList selectedSyncBeats READ selectedSyncBeats WRITE
                 setSelectedSyncBeats NOTIFY syncBeatsChanged)
  // Whether the last right-click hit a chord — enables the "set loop
  // start/end" context-menu items.
  Q_PROPERTY(bool contextMenuHasTarget READ contextMenuHasTarget NOTIFY
                 contextMenuTargetChanged)
  /** Whether the last right-click hit a note: its information to copy. */
  Q_PROPERTY(bool contextMenuHasNote READ contextMenuHasNote NOTIFY
                 contextMenuTargetChanged)
  // Real-time tempo-model visualization (shown beneath the score, toggled from
  // the Advanced menu). The model is fed by the follower; the flag mirrors the
  // persisted config setting.
  Q_PROPERTY(dgk::TempoVizModel *tempoVizModel READ tempoVizModel CONSTANT)
  Q_PROPERTY(bool tempoVisualizationEnabled READ tempoVisualizationEnabled
                 NOTIFY tempoVisualizationEnabledChanged)
  // The take's final score (0–100) and its component breakdown (e.g.
  // "tempo 87 · sync 92"), set when the piece's last notes are released;
  // −1 = no banner. QML shows them as the end-of-piece banner and dismisses
  // via dismissFinalScore().
  Q_PROPERTY(int finalScore READ finalScore NOTIFY finalScoreChanged)
  Q_PROPERTY(QString finalScoreBreakdown READ finalScoreBreakdown NOTIFY
                 finalScoreChanged)
  //! The reasoning behind the banner's score, for its expandable panel: one
  //! entry per component, each {label, score, detail}.
  Q_PROPERTY(QVariantList finalScoreMetrics READ finalScoreMetrics NOTIFY
                 finalScoreChanged)
  // Post-take tuning: the tempo model's smoothing memory γ, exposed as a
  // slider once the take is over — writing it re-fits the whole take (curve,
  // tooltips, stats, layout warp) so the effect is observable immediately.
  Q_PROPERTY(bool smoothingTunerVisible READ smoothingTunerVisible NOTIFY
                 smoothingTunerVisibleChanged)
  Q_PROPERTY(double tempoSmoothing READ tempoSmoothing WRITE setTempoSmoothing
                 NOTIFY tempoSmoothingChanged)
  // The score reads as the belt of a treadmill: at either end it wraps a
  // quarter turn around a cylinder and runs away from the viewer. The
  // cylinder's radius is this fraction of the parchment's height, so that the
  // two keep their proportions when the score is zoomed — a rod does not get
  // thinner because the belt on it got wider. 0 = flat ends.
  Q_PROPERTY(double rollRadiusRatio READ rollRadiusRatio WRITE
                 setRollRadiusRatio NOTIFY rollRadiusRatioChanged)
  // How far short of the view's edge the belt goes edge-on, in pixels: the
  // strip outside it is backdrop and nothing else.
  Q_PROPERTY(double rollMargin READ rollMargin WRITE setRollMargin NOTIFY
                 rollMarginChanged)
  // How steeply the belt falls into shadow as it turns: it is darkened by
  // cos(turn) raised to this power, so 1 is the plain Lambert law and higher
  // values keep it lit until the last moment.
  Q_PROPERTY(double rollShadePower READ rollShadePower WRITE setRollShadePower
                 NOTIFY rollShadePowerChanged)
  // How much clear parchment there is around the notation, in pixels. The
  // parchment is sized to the score's skyline, so this is margin on top of
  // everything the engraving actually puts there — at its ends as well as
  // above and below.
  Q_PROPERTY(double beltPadding READ beltPadding WRITE setBeltPadding NOTIFY
                 beltPaddingChanged)
  // How many pixels of the cylinders show past the parchment they carry, top
  // and bottom. 0 hides them.
  Q_PROPERTY(double rollerOverhang READ rollerOverhang WRITE setRollerOverhang
                 NOTIFY rollerOverhangChanged)
  // How far down the view the title's ornament reaches, from QML: zooming in
  // stops before the treadmill would come within a margin of it.
  Q_PROPERTY(double titleClearance READ titleClearance WRITE setTitleClearance
                 NOTIFY titleClearanceChanged)
  // How far up from the view's bottom what is under the score reaches (the
  // virtual keyboard, say), from QML: the parchment is centred between that
  // and the title, and zooming in stops before it would reach either. 0: as
  // far as the title's, the parchment centred in the view.
  Q_PROPERTY(double bottomClearance READ bottomClearance WRITE
                 setBottomClearance NOTIFY bottomClearanceChanged)
  // How far down and up the title and what is under the score reach with
  // everything between them and the window's edges at its tightest, from QML:
  // where zooming in stops, having pushed them there.
  Q_PROPERTY(double tightestTitleClearance READ tightestTitleClearance WRITE
                 setTightestTitleClearance NOTIFY tightestTitleClearanceChanged)
  Q_PROPERTY(
      double tightestBottomClearance READ tightestBottomClearance WRITE
          setTightestBottomClearance NOTIFY tightestBottomClearanceChanged)
  // The room the parchment has without pushing anything, from QML: the default
  // zoom stays within it, only the user's own goes further.
  Q_PROPERTY(double restingParchmentHeight READ restingParchmentHeight WRITE
                 setRestingParchmentHeight NOTIFY restingParchmentHeightChanged)
  // The parchment's height in the view, for QML to make room for it.
  Q_PROPERTY(
      double parchmentHeight READ parchmentHeight NOTIFY parchmentHeightChanged)
  // Where the parchment's top edge is in the view, and the right edge of the
  // left cylinder, wherever it has rolled to: for what is set by them (a
  // recording's thumbnail tucked behind the parchment).
  Q_PROPERTY(
      double parchmentTop READ parchmentTop NOTIFY parchmentGeometryChanged)
  Q_PROPERTY(double leftBarrelRight READ leftBarrelRight NOTIFY
                 parchmentGeometryChanged)
  // The staves' mode arrows, for keyboard navigation and screen readers (see
  // Main.qml): per played staff, upper first, {staff, mode (its name),
  // previous, next (their rectangles in the view)}.
  Q_PROPERTY(QVariantList staffModeControls READ staffModeControls NOTIFY
                 staffModeControlsChanged)

  dgk::Inject<IOrchestrionNotationInteractionProcessor> interactionProcessor{
      this};
  dgk::Inject<ILoopBoundariesController> loopBoundariesController{this};
  dgk::Inject<mu::notation::INotationConfiguration> configuration{this};
  dgk::Inject<mu::notation::INotationContextConfiguration> contextConfiguration{
      this};
  dgk::Inject<mu::project::IProjectSession> projectSession{this};
  dgk::Inject<IOrchestrion> orchestrion{this};
  //! For the Orchestrion palette (see OrchestrionPalette.h): what this view
  //! paints itself — highlights, loop markers, the beat grid — follows the
  //! theme the View menu chose.
  dgk::Inject<muse::ui::IUiConfiguration> uiConfiguration{this};
  dgk::Inject<ISegmentRegistry> chordRegistry{this};
  dgk::Inject<muse::actions::IActionsDispatcher> dispatcher{this};
  dgk::Inject<IOrchestrionSequencerConfiguration> sequencerConfiguration{this};
  dgk::Inject<IStaffModes> staffModes{this};
  dgk::Inject<IVisibleScore> visibleScore{this};
  dgk::Inject<IScoreTargets> scoreTargets{this};

public:
  explicit OrchestrionNotationPaintView(QQuickItem *parent = nullptr);
  ~OrchestrionNotationPaintView() override;

  Q_INVOKABLE void loadOrchestrionNotation();

  QVariantList staffModeControls() const { return m_staffModeControls; }
  /** Steps a staff's mode, as its arrow does. */
  Q_INVOKABLE void stepStaffMode(int staff, bool next);
  /**
   * Keeps the staves' modes uncovered, while one of their controls has the
   * keyboard's focus; or lets the cylinder roll back over them a while after.
   */
  Q_INVOKABLE void holdModesUncovered(bool hold);
  /** The arrow with the keyboard's focus: none, staff < 0. */
  Q_INVOKABLE void focusStaffModeArrow(int staff, bool next);

  QString hoveredNoteInfo() const;
  QPointF hoveredNoteInfoPos() const;
  QVariantList syncBeats() const { return m_syncBeats; }
  void setSyncBeats(const QVariantList &);
  int activeSyncBeat() const { return m_activeSyncBeat; }
  void setActiveSyncBeat(int);
  QVariantList selectedSyncBeats() const { return m_selectedSyncBeatList; }
  bool highlightNotes() const { return m_highlightNotes; }
  void setHighlightNotes(bool);
  QVariantMap followSpan() const { return m_followSpanMap; }
  void setFollowSpan(const QVariantMap &);
  void setSelectedSyncBeats(const QVariantList &);
  int hoveredNoteInfoPlacement() const { return m_hoveredNoteInfoPlacement; }
  TempoVizModel *tempoVizModel() { return &m_tempoVizModel; }
  bool tempoVisualizationEnabled() const;
  int finalScore() const { return m_finalScore; }
  QString finalScoreBreakdown() const { return m_finalScoreBreakdown; }
  QVariantList finalScoreMetrics() const { return m_finalScoreMetrics; }
  Q_INVOKABLE void dismissFinalScore();
  bool smoothingTunerVisible() const;
  double tempoSmoothing() const;
  void setTempoSmoothing(double memory);
  double rollRadiusRatio() const { return m_rollRadiusRatio; }
  void setRollRadiusRatio(double ratio);
  double titleClearance() const { return m_titleClearance; }
  void setTitleClearance(double clearance);
  double bottomClearance() const { return m_bottomClearance; }
  void setBottomClearance(double clearance);
  double tightestTitleClearance() const { return m_tightestTitleClearance; }
  void setTightestTitleClearance(double clearance);
  double tightestBottomClearance() const { return m_tightestBottomClearance; }
  void setTightestBottomClearance(double clearance);
  double restingParchmentHeight() const { return m_restingParchmentHeight; }
  void setRestingParchmentHeight(double height);
  double parchmentHeight() const { return m_parchmentHeight; }
  double parchmentTop() const { return m_parchmentTop; }
  double leftBarrelRight() const { return m_leftBarrelRight; }
  double rollMargin() const { return m_rollMargin; }
  void setRollMargin(double margin);
  double rollShadePower() const { return m_rollShadePower; }
  void setRollShadePower(double power);
  double beltPadding() const { return m_beltPadding; }
  void setBeltPadding(double padding);
  double rollerOverhang() const { return m_rollerOverhang; }
  void setRollerOverhang(double overhang);

  bool contextMenuHasTarget() const;
  bool contextMenuHasNote() const { return !m_contextMenuNoteInfo.isEmpty(); }
  /**
   * The note right-clicked, to the clipboard: where it is, and how the
   * performance played it, if one is played.
   */
  Q_INVOKABLE void contextMenuCopyNoteInfo();
  Q_INVOKABLE void contextMenuSetLoopStart();
  Q_INVOKABLE void contextMenuSetLoopEnd();
  Q_INVOKABLE void clearLoop();

signals:
  void mouseActivity();
  void hoveredNoteInfoChanged();
  void syncBeatsChanged();
  void followSpanChanged();
  /** A beat's marker was clicked; `add`, with Ctrl. */
  void syncBeatClicked(int beat, bool add);
  void contextMenuTargetChanged();
  //! Right-click: ask QML to pop up the loop context menu at \p position
  //! (view-local coordinates).
  void contextMenuRequested(QPointF position);
  void tempoVisualizationEnabledChanged();
  void finalScoreChanged();
  void smoothingTunerVisibleChanged();
  void tempoSmoothingChanged();
  void rollRadiusRatioChanged();
  void titleClearanceChanged();
  void bottomClearanceChanged();
  void tightestTitleClearanceChanged();
  void tightestBottomClearanceChanged();
  void restingParchmentHeightChanged();
  void parchmentHeightChanged();
  void parchmentGeometryChanged();
  void rollMarginChanged();
  void staffModeControlsChanged();
  void rollShadePowerChanged();
  void beltPaddingChanged();
  void rollerOverhangChanged();

private:
  void onLoadNotation(mu::notation::INotationPtr notation) override;
  void onUnloadNotation(mu::notation::INotationPtr notation) override;
  void onMatrixChanged(const muse::draw::Transform &oldMatrix,
                       const muse::draw::Transform &newMatrix,
                       bool overrideZoomType = true) override;
  void onViewSizeChanged() override;
  void subscribe(const IOrchestrionSequencer &sequencer,
                 const IModifiableItemRegistry &registry);
  void constrainScorePosition();
  /** Publishes which bars are on screen (see IVisibleScore). */
  void updateVisibleTicks();
  /**
   * The logical y that puts the parchment in the middle of the view — the
   * page's own margins are not symmetric about the music, so centring those
   * leaves the belt and its cylinders sitting off centre. Shared by the
   * constraint and by the follow, which both place the canvas: if they
   * disagree, they pull it up and down between them.
   */
  double centredTopY(double scaling) const;
  //! (Re)connect the follow to \p window's per-frame hook.
  void connectFrameTick(QQuickWindow *window);
  //! Clamp a desired viewport-left (logical) so the empty space past either end
  //! of the system never exceeds the max padding (and a system narrower than
  //! the view stays centered). Shared by manual constraint and auto-follow.
  double clampLeftX(double desiredLeftX, double scaling) const;
  //! The next barline past which the reading does not carry on from unrolled
  //! (playback) tick \p utick, and where it resumes — see
  //! ScoreFollower::Barrier. Found from the score's expanded repeat list,
  //! whose unrolled ticks are the sequencer's: the reading is linear through
  //! consecutive unrolled segments as long as each starts at the score tick
  //! where the previous ends; the first that doesn't (a jump back at a
  //! repeat's end, a volta skipped, a D.S./coda) or the last one is left at
  //! the end of its last measure, and the reading resumes at the start of the
  //! segment after it. With it, the unrolled tick of the first note after the
  //! jump — the first chord (any track) in the segment resumed at, or the
  //! jump itself — for the anticipation (see resumeExpectedInMs()).
  struct BarrierAhead
  {
    ScoreFollower::Barrier barrier;
    std::optional<int> resumeUtick;
  };
  std::optional<BarrierAhead> nextBarrier(int utick) const;
  void setViewMode(mu::notation::ViewMode);
  void applyBarNumbers(mu::notation::INotation &);
  bool eventFilter(QObject *watched, QEvent *event) override;
  void paint(QPainter *painter) override;
  void paintNotationUnderlay(QPainter *painter) override;
  //! Orchestrion-styled loop boundaries (replaces MuseScore's orange flags):
  //! slate pill handles with a pearl accent, plus — via the underlay — a
  //! soft slate tint across the looped span.
  void paintLoopMarkers(muse::draw::Painter *painter) override;
  void paintLoopRegionUnderlay(QPainter *painter);
  //! Loop-marker palette: the wallpaper's own backdrop colour for the
  //! handles and the region shading, the accent for the dot on the tab.
  QColor loopHandleColor() const;
  QColor loopAccentColor() const;
  //! Post-take: a vertical grid line behind the score at each beat of the
  //! fitted tempo curve. With the performance warp baked (x = performed
  //! time), the lines' spacing is the performed beat duration: they spread
  //! where the performer slowed and bunch where they rushed.
  void paintBeatLines(QPainter *painter);
  //! Everything this view draws — background, highlights, notation, loop
  //! marks, timing gauges — in one call, so that it can be rendered either
  //! straight onto the item or into the roll buffer.
  void paintContents(QPainter *painter);
  /** The notes of the chords a wrong key is held against, in red. */
  void paintWrongNotes(QPainter *painter);
  /**
   * Zooming is bounded by the machine the score sits on: wound right out, the
   * parchment has to fit between the two cylinders — nothing left on either
   * roll — and wound in, the belt must not climb into the title. Both ends
   * are closed forms, since the cylinders' size follows the parchment's.
   */
  void setScaling(qreal scaling, const muse::PointF &pos,
                  bool overrideZoomType = true) override;
  std::pair<double, double> scalingLimits() const;

  //! The margin and core radius the rolls are drawn with, clamped to what the
  //! view can hold. Shared by the painting and by the scroll limits, which
  //! stop when the parchment's end reaches a cylinder's crown.
  std::pair<double, double> rollBase() const;
  /**
   * The whole treadmill's geometry, sampled once and then passed around.
   * Sampled, because paint() runs on the render thread while the main thread
   * may be scrolling the canvas: anything that reads the matrix again part
   * way through a frame draws its share of the picture at a slightly later
   * scroll position than the rest, and the parchment, the rolls, the
   * cylinders and the tacks drift apart by a pixel or two — a jitter that
   * shows only while the score is moving, and never once it is still.
   */
  struct BeltGeometry
  {
    bool valid = false;
    QRectF paper;       //!< the parchment, in logical (score) coordinates
    double originX = 0; //!< where logical 0 falls on the view's axes...
    double originY = 0;
    double scaling = 1; //!< ...and the scale that goes with it
    double viewWidth = 0;
    double viewHeight = 0;
    //! The rows the parchment occupies, clamped to the view. Only these have
    //! to be rendered into the roll buffers and warped: everywhere else the
    //! wallpaper is the same all the way across, so wrapping it changes
    //! nothing.
    double bandTop = 0;
    double bandBottom = 0;
    double margin = 0;
    //! How far the left cylinder has rolled in from its place, uncovering
    //! the staves' modes (see m_modesReveal)
    double leftInset = 0;
    double core = 0; //!< the bare cylinder
    double radius[2] =
        {}; //!< what each end actually wraps around: [left, right]

    double viewX(double logicalX) const { return originX + logicalX * scaling; }
    double viewY(double logicalY) const { return originY + logicalY * scaling; }
    //! How far the parchment has run, in view pixels: what turns the rolls.
    double travel() const { return -originX; }
    double wrap(bool leftEnd) const { return radius[leftEnd ? 0 : 1]; }
    //! Where the parchment leaves the flat run and starts round the cylinder.
    //! How far short of the view's edge this end's belt turns edge-on
    double edgeMargin(bool leftEnd) const
    {
      return leftEnd ? margin + leftInset : margin;
    }
    double tangent(bool leftEnd) const
    {
      return leftEnd ? edgeMargin(true) + wrap(true)
                     : viewWidth - margin - wrap(false);
    }
    //! The view x of the parchment's near end at this cylinder, before the
    //! wrap is taken into account.
    double flatEnd(bool leftEnd) const
    {
      return viewX(leftEnd ? paper.left() : paper.right());
    }
  };
  BeltGeometry sampleBelt() const;

  /**
   * One end of the belt. The flat run of the score spans [radius, width() -
   * radius]; past its tangent point the belt turns a quarter circle away from
   * the viewer, so the last `radius` pixels of the view show
   * `radius * pi / 2` pixels of score — including what lies just beyond the
   * view — squeezed as the sine of the turn and shaded as its cosine.
   */
  void paintRoll(QPainter *painter, const BeltGeometry &belt, bool leftEnd);
  /**
   * The stretch of score one roll shows, rendered flat at device resolution
   * with item x = \p originX at the image's left edge. \p clipItem, when
   * given, restricts the painting to that slice of it — everything outside is
   * left as it was, which is what makes the strip cache worth having.
   */
  void renderStrip(QImage &image, int originX, int originY, int logicalWidth,
                   int logicalHeight, double dpr,
                   const QRectF *clipItem = nullptr);
  /**
   * One end's flat strip, kept between frames. While the score is scrolling,
   * this frame's strip is the last one shifted along, so only the sliver of
   * belt that has just come into it has to be painted — the rest is a row-wise
   * move. Everything in it travels with the parchment (its own fill is
   * uniform, its grain is anchored in score space, the ink and the highlights
   * move with the notes), which is what makes the shift legitimate; the
   * wallpaper, which is pinned to the viewport and would smear, is outside the
   * band and no longer in here.
   */
  struct StripCache
  {
    QImage image;
    bool valid = false;
    int originX = 0, originY = 0, logicalWidth = 0, logicalHeight = 0;
    double dpr = 0, scaling = 0;
    //! The belt travel the pixels correspond to, which lags the current one
    //! by up to half a device pixel — the blit carries that remainder.
    double travel = 0;
    //! Frames since it was painted in full; a full repaint every so often is
    //! the backstop for anything that changed in place without scrolling.
    int age = 0;
  };
  //! Prepare one end's strip for this frame, in full or by shifting.
  StripCache &updateStrip(bool leftEnd, const BeltGeometry &belt, int originX,
                          int originY, int logicalWidth, int logicalHeight,
                          double dpr);
  //! (Re)build the backdrop that fills the margins, where the belt has
  //! already gone. A no-op unless the view size or the backdrop changed.
  void ensureMarginBackdrop();
  /**
   * The parchment, in logical (score) coordinates: everything the engraving
   * lays out — the staves and whatever the skyline says sticks out of them —
   * grown by beltPadding on every side. Nothing when no score is laid out.
   */
  std::optional<QRectF> beltRect() const;
  //! What the parchment is sized to before its padding: everything the
  //! engraving lays out, staves and skyline, in logical coordinates.
  std::optional<QRectF> scoreExtent() const;
  /**
   * Where the staff-mode choice is drawn for each played staff, and what it
   * offers, in view coordinates: left of the left cylinder, where it has
   * rolled in from (see m_modesReveal), level with the staff's middle.
   */
  StaffModeSelector::Layout staffSelectorLayout() const;
  /**
   * Where a target a demo can point at is, in the window (see
   * IScoreTargets::position).
   */
  std::optional<QPointF> targetPosition(const QString &target) const;
  /**
   * The height of the score's first staff, in logical coordinates: what the
   * staff-mode choice is sized to. 0 when no score is laid out.
   */
  double staffHeight() const;
  /**
   * The pointer is at `pos` (item coordinates), or has left: returns whether
   * it is on a staff-mode choice.
   */
  bool hoverStaffSelector(std::optional<QPointF> pos);
  /** What the staff mode under the pointer is; nothing for an arrow. */
  QString staffSelectorTooltip(const StaffModeSelector::Hit &) const;
  //! The parchment itself, drawn behind the notation (from the underlay hook)
  //! so that the score reads as printed on something.
  void paintBelt(QPainter *painter);
  /**
   * The cylinders the parchment is wound on, at either end: as wide as their
   * diameter, a little taller than the parchment, lit as a barrel. Drawn last
   * and clipped to where they are not covered — the overhang above and below
   * the parchment, and whatever crown the parchment has not yet come round.
   */
  void paintRollers(QPainter *painter, const BeltGeometry &belt);
  //! Where the parchment's near end lies on the view's x axis, following it
  //! around the cylinder once it is past the tangent point.
  double paperEdgeX(const BeltGeometry &belt, bool leftEnd) const;
  /**
   * A little tile of grain, laid over the parchment and the cylinders so that
   * neither is a perfectly flat fill. Built once, from a fixed seed, so the
   * same flecks land in the same places every run.
   */
  const QPixmap &grainTile();
  //! How much light the cylinder's surface catches at \p across (−1 to 1 over
  //! the barrel, 0 at the crown).
  static double barrelLight(double across);
  //! Turns of parchment already wound past this end's tangent point: none at
  //! the end the score is wound back to, the whole roll at the other.
  double woundTurns(const BeltGeometry &belt, bool leftEnd) const;
  void onMousePressed(const QPointF &pos, Qt::KeyboardModifiers modifiers,
                      Qt::MouseButton button);
  void onMouseDragged(const QPointF &pos, Qt::MouseButtons buttons);
  void onMouseReleased(Qt::MouseButton button);
  void onMouseMoved(const QPointF &pos);
  //! The loop-boundary flag at \p logicPos (canvas coordinates), if any.
  std::optional<mu::notation::LoopBoundaryType>
  loopFlagAt(const muse::PointF &logicPos) const;
  //! Move the dragged loop boundary to the chord under \p logicPos.
  void dragLoopBoundaryTo(const muse::PointF &logicPos);
  void updateHoveredNoteInfo(const QPointF &itemPos);
  void setHoveredNoteInfo(const QString &info, const QPointF &itemPos);
  /**
   * What shows the thing at the segment on the track: its notes and their
   * ties, or the rests it spans. `played` restricts a chord to the notes the
   * sequencer plays it with (see IChord::GetEngravingNotes).
   */
  std::vector<mu::engraving::EngravingItem *>
  getRelevantItems(TrackIndex track, const mu::engraving::Segment *segment,
                   const IChord *played = nullptr) const;
  void OnTransitions(const std::map<TrackIndex, ChordTransition> &transitions);
  /**
   * Runs `handle` with m_eventAgeMs telling how long ago what the sequencer
   * tells happened (see IOrchestrionSequencer::EventTime).
   */
  void handleAged(const IOrchestrionSequencer &,
                  const std::function<void()> &handle);
  //! Per rendered frame: advance the scroll and the estimate, and sample the
  //! debug tempo strip.
  void onFrameTick();
  /**
   * Whether the performer plays the staff (0 = right hand, 1 = left): what
   * is judged.
   */
  bool isPerformedStaff(int staff) const;
  //! Measure this batch's played velocities against each hand's smoothed
  //! loudness curve — the dynamics counterpart of the timing judgments.
  //! \p resumingHands are the hands whose estimate just restarted after a
  //! stop, so their swell restarts too.
  std::map<int /*staff*/, std::vector<PositionEstimator::Judgment>>
  judgeDynamics(double nowMs, const std::map<int /*staff*/, double> &velocities,
                const std::vector<int> &resumingHands);
  //! Bake the take's fitted tempo curve into the score layout, so the page
  //! shows performed time and the coloured performance notes sit at
  //! residual-only offsets. Fires once per take, when it is over (end of
  //! piece or an interruption); self-guards on the proportional-spacing
  //! mode. Animated by default; instant when re-tuning.
  void bakePerformanceWarp(bool animate = true);
  void applyWarpStep();
  //! The take is over (interruption or end of piece): hand its recording to
  //! the automatic player — the play button now replays the performance —
  //! and bake its tempo curve into the layout.
  void endTake();
  //! Arm (or disarm) the play button with the finished take, per the current
  //! play mode: the raw performance, its fitted-tempo idealization, or
  //! nothing (metronomic playback).
  void pushReplayTake();
  //! The take's events time-warped onto the fitted tempo curve: each event
  //! shifted by the (interpolated) fitted error at its time, so what plays
  //! is the spline — the performance minus its per-note jitter.
  std::vector<ReplayEvent> fittedTempoEvents() const;
  //! Re-fit the whole take with the configured smoothing memory and refresh
  //! everything derived from it (ribbon, tooltips, stats, layout warp).
  void retuneTake();
  //! The re-fit itself: judge every take onset against one full-hindsight
  //! (unbounded-window) spline and push the verdicts through the
  //! display/stats pipeline. Runs once when the take ends — the live,
  //! bounded-window verdicts are provisional — and again per γ retune.
  void refitTakeJudgments();
  //! Back to the ideal (notated) spacing — a fresh take is starting.
  void clearPerformanceWarp();
  void updateNotation();
  /**
   * Scrolls the score's end into view, as far as scrolling goes.
   */
  void showEnd();

  // ScoreFollower::Canvas
  double viewWidth() const override { return width(); }
  double viewScaling() const override { return currentScaling(); }
  double anchorX() const override;
  void centerOn(double logicalX) override;
  //! From the live tempo and position of the hands being tracked (the
  //! earliest of them) to m_resumeUtick — or nothing while none is. The
  //! estimated position is never taken past the next note to play
  //! (m_focusUtick): between onsets the tracker extrapolates at the last
  //! tempo, through a hesitation as through a held note, and a jump must not
  //! be anticipated on notes the performer has not got to yet. So a freeze
  //! leaves the expected time at what separates the next note from the jump,
  //! while a note held before the jump lets it run down to the lead.
  std::optional<double> resumeExpectedInMs() const override;
  void wheelEvent(QWheelEvent *event) override;
  //! Zoom the score in/out about the cursor in response to a Ctrl-modified
  //! wheel event (mouse wheel or two-finger trackpad swipe).
  void zoomBy(const QWheelEvent &event);
  //! Pan the canvas by \p physicalDx physical pixels; returns whether it moved
  //! (false ⇒ clamped at an edge). Drives the KineticScroller.
  bool moveCanvasBy(qreal physicalDx);
  float hitWidth() const;

  // The chords a wrong key is held against (see
  // IOrchestrionSequencer::WrongNotes).
  std::vector<const IChord *> m_wrongChords;
  // Live highlight per track (ringing or upcoming note).
  std::unordered_map<int, Highlight> m_boxes;
  // Highlights of just-ended notes, fading out (owns its own timer/clock).
  HighlightFader m_fader;
  // Timing-judgment feedback: per-onset error gauges next to the notes plus
  // the recent-error box plot, drawn on top of the notation.
  TimingFeedbackOverlay m_timingOverlay;
  // Set on any interruption of play (stop/jump, click, swipe, manual zoom):
  // the stats stay readable, but start over when playing resumes.
  bool m_timingStatsStale = false;
  // The latest gesture's raw controller velocity per hand (empty for
  // velocity-less devices), from HandNoteEvents — which fires just before the
  // transitions batch the gesture causes; consumed by that batch's onsets.
  std::optional<float> m_pendingHandVelocity[2] = {}; // [0]=right, [1]=left

  // The take's onsets, for baking the performance's tempo warp into the
  // layout: identity (staff, tMs) to look up the final revised error in the
  // overlay, plus the onset's engraved (score) tick and playback tick.
  struct TakeOnsetRecord
  {
    int staff;
    double tMs;
    int scoreTick;
    double utick;
    // The same instant on the replay recording's clock, linking the onset's
    // fitted error to the recorded events (for the fitted-tempo replay).
    double eventMs;
    // The onset's engraved segment element, for its live x (follows the
    // warp morph) — anchors the post-take beat grid.
    const mu::engraving::EngravingItem *anchor = nullptr;
  };
  std::vector<TakeOnsetRecord> m_takeOnsetRecords;
  // The take's raw input events (times relative to its first event) for the
  // post-take replay, and the earliest score tick it struck — where the
  // replay rewinds to.
  std::vector<ReplayEvent> m_replayEvents;
  QElapsedTimer m_replayClock;
  /**
   * While handling what the sequencer tells (see handleAged): how long ago it
   * happened, in ms, to be taken off the clocks' times; 0 otherwise.
   */
  double m_eventAgeMs = 0.0;
  int m_replayStartTick = std::numeric_limits<int>::max();
  // Whether the recorded take is finished (armed for replay): a play-mode
  // change may then re-arm it, but never a half-recorded one.
  bool m_takeOver = false;
  // The baked warp (score tick → warped ticks) and its ease-in animation.
  std::vector<std::pair<int, double>> m_warpTable;
  QTimer m_warpTimer;
  double m_warpProgress = 0.0;
  bool m_warpBaked = false;
  // The final-score banner fires once per take, when the piece's last notes
  // are released; re-armed when the stats restart. −1 = no banner showing.
  bool m_finalScoreShown = false;
  int m_finalScore = -1;
  QString m_finalScoreBreakdown;
  QVariantList m_finalScoreMetrics;

  bool m_constrainingScorePosition = false;
  // The view shows the score's start, and is to keep showing it (see
  // constrainScorePosition)
  bool m_atStart = false;
  // The score is at the default zoom, which follows the view's size, the user
  // not having zoomed since it was opened
  bool m_defaultZoom = false;
  /**
   * The zoom the user last chose, 0 if none yet: what the view goes back to
   * once what made it zoom out (a demo's rows, the keyboard, ...) has gone.
   */
  double m_chosenScaling = 0.0;
  // The view itself is setting the zoom, not the user
  bool m_zoomingItself = false;
  /** Whether the score is laid out on its one line, as the view shows it. */
  bool laidOutOnLine() const;
  QPoint m_lastCursorPos{-1, -1};

  // Rolling state of the tempo model for the visualization strip; fed by the
  // follower. Declared before m_follower so it exists when the follower (which
  // writes to it) is constructed.
  TempoVizModel m_tempoVizModel;

  // Where each hand has got to, and the event the page keeps in view — the
  // leading hand's reading (see ReadingFocus). Cleared when the position
  // jumps; the jump's transitions batch repopulates it.
  ReadingFocus m_readingFocus;
  // Turns the played events into a page-turning scroll at the user's zoom.
  // While it drives the canvas (centerOn), m_drivingScroll makes
  // constrainScorePosition() yield so it isn't undone.
  ScoreFollower m_follower;
  // Where each hand has got to, and how far each onset fell from the
  // performer's own smooth curve: the grading's raw material. Its clock is
  // this view's — the timestamps it hands back identify the onsets.
  PositionEstimator m_estimator;
  QElapsedTimer m_clock;
  //! The unrolled tick of the focus — the next note to play — and of the
  //! first note after the jump ahead of it, when there is one (see
  //! nextBarrier / resumeExpectedInMs).
  std::optional<int> m_focusUtick;
  std::optional<int> m_resumeUtick;
  // The loudness curves the dynamics judgments are measured against: one per
  // hand, fed the controller velocities. Not the estimator's business —
  // loudness is not position — but the same smoother serves.
  std::map<int /*staff*/, PositionSmoother> m_loudness;
  bool m_drivingScroll = false;
  QMetaObject::Connection m_frameTickConnection;

  // Background left-drag pans the canvas (done by the base view); we sample the
  // drag so releasing it adds a kinetic throw via m_kineticScroller.
  bool m_canvasDragging = false;
  QPointF m_lastDragPos;

  // Kinetic ("flick") horizontal scrolling: a trackpad swipe can be "thrown"
  // and the viewport keeps gliding until it slows to a stop or hits the edge.
  KineticScroller m_kineticScroller;
  QString m_hoveredNoteInfo;
  QPointF m_hoveredNoteInfoPos;
  int m_hoveredNoteInfoPlacement = 0;

  // The beats tapped to sync a video (see syncBeats): where they are in the
  // score as written, the one the video is at, the one before it (shrinking
  // back as the new one grows), since when, and the one under the pointer
  // (to be clicked).
  QVariantList m_syncBeats;
  std::vector<int> m_syncBeatTicks;
  /**
   * Whether a beat's marker runs along the parchment's bottom edge rather
   * than its top: the lane changes at each jump back (a repeat), so that a
   * passage's passes don't hide one another.
   */
  std::vector<bool> m_syncBeatLowLane;
  QVariantList m_selectedSyncBeatList;
  // Following a video: whether notes light up; the span it is in, how far
  // into it and how long from its end it was when told, since when.
  bool m_highlightNotes = true;
  QVariantMap m_followSpanMap;
  std::pair<int, int> m_followSpan{-1, -1};
  double m_followFraction = 0.0;
  double m_followMsLeft = 0.0;
  QElapsedTimer m_followSpanSince;
  QElapsedTimer m_followBandShown;
  bool followBandFadingIn() const;
  QTimer m_followSpanAnimation;
  bool m_followSpanAnimationConnected = false;
  void paintFollowSpan(QPainter *);
  std::set<int> m_selectedSyncBeats;
  int m_activeSyncBeat = -1;
  int m_previousSyncBeat = -1;
  QElapsedTimer m_syncBeatSince;
  QTimer m_syncBeatAnimation;
  bool m_syncBeatAnimationConnected = false;
  int m_hoveredSyncBeat = -1;
  /** Where a beat is across the page, in the score's coordinates. */
  std::optional<double> syncBeatX(int writtenTick) const;
  /** Where a beat's marker is, in the score's coordinates: none if nowhere. */
  std::optional<QPointF> syncBeatPoint(int beat) const;
  /** The marker at `logical`, -1 if none: the nearest to the active one. */
  int syncBeatAt(const QPointF &logical) const;
  void setHoveredSyncBeat(int beat);
  void paintSyncBeats(QPainter *);

  // Chord under the last right-click, acted on by the context-menu items.
  std::optional<ILoopBoundariesController::ChordTicks> m_contextMenuTarget;
  /** What contextMenuCopyNoteInfo copies, told as the menu opens. */
  QString m_contextMenuNoteInfo;
  /** The information of a note, as copied; empty if not a note. */
  QString noteInformation(const mu::engraving::EngravingItem *) const;

  // The loop-boundary flag being dragged, if any. While set, mouse events are
  // filtered away from the base view so it doesn't pan or select alongside.
  std::optional<mu::notation::LoopBoundaryType> m_draggedLoopBoundary;
  // A horizontal-resize override cursor is active (hovering a loop flag).
  bool m_loopFlagCursor = false;

  StaffModeSelector m_staffSelector;
  // A pointing-hand override cursor is active (hovering a staff-mode arrow).
  bool m_staffSelectorCursor = false;
  // The tooltip shown is the staff-mode choice's.
  bool m_staffSelectorTooltip = false;
  // The mouse button went down on a staff-mode choice: until it is released,
  // the mouse is the choice's.
  bool m_staffSelectorClick = false;

  // The treadmill ends: the cylinder radius and the scratch buffer the belt
  // is rendered flat into before being wrapped around it (device pixels,
  // reused between frames).
  double m_rollRadiusRatio = 0.0;
  double m_titleClearance = 0.0;
  double m_bottomClearance = 0.0;
  double m_tightestTitleClearance = 0.0;
  double m_tightestBottomClearance = 0.0;
  double m_restingParchmentHeight = 0.0;
  double m_parchmentHeight = 0.0;
  double m_parchmentTop = 0.0;
  double m_leftBarrelRight = 0.0;
  /** bottomClearance, or the title's when it is 0. */
  double effectiveBottomClearance() const;
  double m_rollMargin = 0.0;
  double m_rollShadePower = 1.0;
  double m_beltPadding = 0.0;
  double m_rollerOverhang = 0.0;
  //! The parchment's centre the last time painting asked for the canvas to be
  //! re-centred, so that a position the constraint cannot reach is asked for
  //! once and not every frame.
  double m_lastRecentreAt = 0.0;
  QPixmap m_grain;
  StripCache m_strip[2]; //!< [left, right]
  //! Something other than the scroll changed what the strips show: paint them
  //! in full next time.
  bool m_stripsDirty = true;
  //! The theme the strips were painted in. Watched rather than subscribed to:
  //! the base view already holds the one currentThemeChanged() subscription
  //! this object may have, and a second would replace it.
  muse::ui::ThemeCode m_stripThemeKey;
  //! The backdrop as the base view lays it down, the whole view's; a colour
  //! instead, when there is no wallpaper
  QPixmap m_marginBackdrop;
  std::optional<QColor> m_marginBackdropColor;
  QSize m_marginBackdropViewSize;
  qint64 m_marginBackdropSourceKey = 0;

  /**
   * The staves' modes are not on the score: the left cylinder rolls in to
   * uncover them, left of it, when a score is opened, for a while, and when
   * the pointer comes over the cylinder's outer half, until a while after it
   * has gone. How far it has (0 to 1):
   */
  double m_modesReveal = 0;
  QVariantAnimation m_modesRevealAnimation;
  QTimer m_modesHideTimer;
  bool m_pointerOverModes = false;
  bool m_modesHeld = false;
  QVariantList m_staffModeControls;
  /** Brings staffModeControls up to date, from the view's thread. */
  void updateStaffModeControls();
  /** The width the staves' modes take, in view pixels. */
  double modesWidth() const;
  /** Whether what is at `pos` is the staves' modes, uncovered. */
  bool modesUncoveredAt(QPointF pos) const;
  void revealModes(bool reveal);
  /**
   * The pointer is at `pos`, or has left: reveals the staves' modes when it
   * is over them or the left cylinder's outer half, and hides them a while
   * after it has gone.
   */
  void pointerNearModes(std::optional<QPointF> pos);
  void paintStaffModes(QPainter *, const BeltGeometry &);
};
} // namespace dgk