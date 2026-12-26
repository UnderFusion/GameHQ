#pragma once
#include <QObject>
#include <memory>

class AppController;
class CaptureLocations;
class ConfigManager;
class FramePumpService;
class NotificationCenter;
class ScreenshotService;
class SoundEngine;

// Creates the capture services and turns their outcomes into library rows,
// sounds and toasts. It works on the owner's members by reference because
// m_sounds and m_notify are only constructed after wireCaptureFeedback()
// returns. The owner passes itself as the parent, so the connections last as
// long as it does.
class CaptureWiring : public QObject
{
public:
    CaptureWiring(const std::unique_ptr<ConfigManager>& config,
                  const std::unique_ptr<CaptureLocations>& locations,
                  const std::unique_ptr<AppController>& controller,
                  const std::unique_ptr<SoundEngine>& sounds,
                  const std::unique_ptr<NotificationCenter>& notify,
                  std::unique_ptr<ScreenshotService>& screenshots,
                  std::unique_ptr<FramePumpService>& framePump, QObject* parent)
        : QObject(parent), m_config(config), m_locations(locations), m_controller(controller)
        , m_sounds(sounds), m_notify(notify), m_screenshots(screenshots), m_framePump(framePump)
    {
    }

    void wireCaptureFeedback();

private:
    void wireCaptureDeletionFeedback();

    const std::unique_ptr<ConfigManager>& m_config;
    const std::unique_ptr<CaptureLocations>& m_locations;
    const std::unique_ptr<AppController>& m_controller;
    const std::unique_ptr<SoundEngine>& m_sounds;
    const std::unique_ptr<NotificationCenter>& m_notify;
    std::unique_ptr<ScreenshotService>& m_screenshots;
    std::unique_ptr<FramePumpService>& m_framePump;
};
