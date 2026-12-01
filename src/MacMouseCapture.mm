#import "MacMouseCapture.h"

#ifdef __APPLE__
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#include <cmath>
#include <utility>

MacMouseCapture::~MacMouseCapture() {
    setCaptured(false, 0.0, 0.0);
}

void MacMouseCapture::setCaptured(bool enable, double globalX, double globalY, DeltaCallback onDelta) {
    if (enable) {
        m_onDelta = std::move(onDelta);
        m_skipWarpSpike = true;
        m_ignoreBeforeTimestamp = [NSProcessInfo processInfo].systemUptime;

        // Отвязываем физическую мышь от системного курсора и один раз фиксируем курсор в центре окна
        CGAssociateMouseAndMouseCursorPosition(false);
        CGWarpMouseCursorPosition(CGPointMake(globalX, globalY));

        if (!m_monitor) {
            const NSEventMask mask =
                NSEventMaskMouseMoved |
                NSEventMaskLeftMouseDragged |
                NSEventMaskRightMouseDragged |
                NSEventMaskOtherMouseDragged;

            id monitor = [NSEvent addLocalMonitorForEventsMatchingMask:mask
                                                               handler:^NSEvent*(NSEvent* event) {
                if (!m_captured || !m_onDelta || ![NSApp isActive]) {
                    return event;
                }
                // Отсекаем события, уже лежавшие в очереди Cocoa до момента захвата
                if ([event timestamp] <= m_ignoreBeforeTimestamp) {
                    return event;
                }

                const double dx = [event deltaX];
                const double dy = [event deltaY];
                if (dx == 0.0 && dy == 0.0) {
                    return event;
                }

                // Страховка от синтетического скачка на первом событии после варпа
                if (m_skipWarpSpike) {
                    m_skipWarpSpike = false;
                    if (std::abs(dx) > 120.0 || std::abs(dy) > 120.0) {
                        return event;
                    }
                }

                m_onDelta(static_cast<float>(dx), static_cast<float>(dy));
                return event;
            }];

            m_monitor = (__bridge_retained void*)monitor;
        }

        m_captured = true;
    } else {
        if (!m_captured && !m_monitor) {
            return;
        }

        m_captured = false;
        m_skipWarpSpike = false;
        m_onDelta = nullptr;

        if (m_monitor) {
            id monitor = (__bridge_transfer id)m_monitor;
            [NSEvent removeMonitor:monitor];
            m_monitor = nullptr;
        }

        CGAssociateMouseAndMouseCursorPosition(true);
    }
}

void MacMouseCapture::recenter(double globalX, double globalY) {
    if (!m_captured) {
        return;
    }
    m_skipWarpSpike = true;
    m_ignoreBeforeTimestamp = [NSProcessInfo processInfo].systemUptime;
    CGWarpMouseCursorPosition(CGPointMake(globalX, globalY));
}

#endif
