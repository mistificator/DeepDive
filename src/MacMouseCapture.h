#pragma once

#ifdef __APPLE__
#include <functional>

class MacMouseCapture {
public:
    using DeltaCallback = std::function<void(float dx, float dy)>;

    MacMouseCapture() = default;
    ~MacMouseCapture();

    MacMouseCapture(const MacMouseCapture&) = delete;
    MacMouseCapture& operator=(const MacMouseCapture&) = delete;

    void setCaptured(bool enable, double globalX, double globalY, DeltaCallback onDelta = {});
    void recenter(double globalX, double globalY);
    bool isCaptured() const { return m_captured; }

private:
    void* m_monitor = nullptr;
    bool m_captured = false;
    bool m_skipWarpSpike = false;
    double m_ignoreBeforeTimestamp = 0.0;
    DeltaCallback m_onDelta;
};

#endif
