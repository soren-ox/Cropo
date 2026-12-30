#pragma once
#include "core.h"
#include "selection.h"
#include "pins.h"
#include "historywindow.h"
#include "recording.h"
#include "ocr.h"
#include <QDialog>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QKeySequenceEdit>
#include <QMenu>
#include <QSettings>
#include <QSystemTrayIcon>
#include <memory>

class LauncherTabs;
class Controller : public QObject {
    Q_OBJECT
  public:
    Controller(QString settingsPath, QObject *parent = nullptr);
    ~Controller() override;
    void showPanel();
    void capture();
    void pastePin();
    void recoverPins();
    void showHistory();
    void quit();
    void selectRecording();

  private:
    enum State { Idle, Preparing, Selecting, Saving };
    void buildPanel();
    void beginCapture(bool recording);
    void startSelectedRecording();
    void recognizeSelection(bool translate);
    void showEnhancements();
    void showShortcuts();
    void setStatus(QString message, bool error = false);
    void updateHotkey(const QKeySequence &sequence);
    bool eventFilter(QObject *object, QEvent *event) override;
    void setQuickKeyEditing(bool editing);
    void restoreGlobalShortcuts();
    void refreshShortcutHints();
    void output(bool save);
    void configureSaveDialog();
    void pinSelection();
    void endCapture(bool restore = true);
    void monitorChanged();
    void persistPins();
    void restoreNextPin();
    void openHistoryPin(QString id);
    State state_ = Idle;
    bool quitting_ = false;
    bool recordingSelection_ = false, quitAfterRecording_ = false;
    int geometryGeneration_ = 0;
    HWND previousForeground_ = nullptr;
    QSettings settings_;
    HistoryStore history_;
    HistoryWindow historyWindow_;
    QTimer pinSaveTimer_;
    QList<SavedPin> restoreQueue_;
    bool restoring_ = true;
    PinManager pins_{this};
    HotkeyService hotkey_;
    HotkeyService historyHotkey_{nullptr, HotkeyService::Slot::History};
    QSystemTrayIcon tray_;
    SurfaceMenu menu_;
    bool quickKeyEditing_ = false;
    QPointer<QKeySequenceEdit> keyEdit_;
    RoundedDialog panel_;
    LauncherTabs *tabs_ = nullptr;
    QLabel *status_ = nullptr;
    QAction *captureAction_ = nullptr;
    QAction *historyAction_ = nullptr;
    QAction *recordAction_ = nullptr, *automaticAction_ = nullptr, *hdrAction_ = nullptr;
    QAction *pinFrameAction_ = nullptr;
    QAction *recoverAction_ = nullptr, *closePinsAction_ = nullptr;
    QPointer<SelectionSession> session_;
    std::unique_ptr<QFileDialog> saveDialog_;
    QFutureWatcher<CaptureFrame> captureWatcher_;
    QFutureWatcher<QString> saveWatcher_;
    Recorder recorder_{this};
    QPointer<RecordingWindow> recordingWindow_;
    QPointer<OcrWindow> ocrWindow_;
    QPointer<RoundedDialog> shortcutWindow_, preferencesWindow_;
};
