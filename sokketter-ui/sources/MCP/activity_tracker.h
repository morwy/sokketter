#ifndef ACTIVITY_TRACKER_H
#define ACTIVITY_TRACKER_H

#pragma once

#include <activity.h>

#include <QPointer>
#include <QtGlobal>

#include <memory>

/**
 * @brief keeps track of the application's background activity (device enumerations and device
 * operations) and announces every change of it with changed(). Used on the GUI thread only.
 */
class activity_tracker : public ui_activity_notifier
{
    Q_OBJECT

public:
    /**
     * @brief counts as one pending device operation from its creation until end() is called,
     * or at the latest until it is destroyed. Shared by the callbacks of an operation, so that an
     * operation whose callbacks are dropped without running (e.g. a watcher deleted before it
     * reported back) cannot leave the application busy forever. Outliving the tracker is safe:
     * ending it then does nothing.
     */
    class device_operation
    {
    public:
        explicit device_operation(activity_tracker *tracker);
        ~device_operation();

        device_operation(const device_operation &) = delete;
        auto operator=(const device_operation &) -> device_operation & = delete;

        /**
         * @brief ends the operation; later calls do nothing.
         */
        auto end() -> void;

    private:
        QPointer<activity_tracker> m_tracker;
        bool m_is_ended = false;
    };

    using ui_activity_notifier::ui_activity_notifier;

    /**
     * @brief records a new device enumeration request; the enumeration is in progress until the
     * request with the returned generation completes.
     * @return the generation of the request, to be handed to end_enumeration().
     */
    auto begin_enumeration() -> quint64;

    /**
     * @brief records that the enumeration request of the given generation completed. Only the
     * latest request ends the enumeration: the library runs only the latest of several queued
     * requests, and a completion of an older run may arrive right before the newer one starts.
     */
    auto end_enumeration(quint64 generation) -> void;

    auto begin_device_operation() -> std::shared_ptr<device_operation>;

    [[nodiscard]] auto activity() const -> ui_activity;

private:
    quint64 m_requested_generation = 0;
    quint64 m_completed_generation = 0;
    int m_pending_device_operations = 0;

    auto end_device_operation() -> void;
};

#endif // ACTIVITY_TRACKER_H
