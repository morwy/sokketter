#ifndef ACTIVITY_H
#define ACTIVITY_H

#pragma once

#include <QObject>

/**
 * @brief background activity of the application that a user would have to wait for.
 */
struct ui_activity
{
    /**
     * @brief a device enumeration (list refresh) is running.
     */
    bool is_enumerating = false;

    /**
     * @brief number of device operations (socket toggles, state reads, authentication, timed
     * resets) that have not completed yet.
     */
    int pending_device_operations = 0;

    [[nodiscard]] auto is_busy() const -> bool
    {
        return is_enumerating || pending_device_operations > 0;
    }
};

/**
 * @brief announces changes of the application's background activity (see ui_activity), so that
 * waiting tools react right away instead of polling.
 */
class ui_activity_notifier : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

signals:
    /**
     * @brief the activity may have changed; emitted on the GUI thread.
     */
    void changed();
};

#endif // ACTIVITY_H
