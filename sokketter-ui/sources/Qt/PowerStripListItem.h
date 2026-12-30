#ifndef POWER_STRIP_LIST_ITEM_H
#define POWER_STRIP_LIST_ITEM_H

#pragma once

#include <libsokketter.h>

#include <QWidget>

#include <optional>

namespace Ui {
    class PowerStripListItem;
}

class PowerStripListItem : public QWidget
{
    Q_OBJECT

public:
    explicit PowerStripListItem(const sokketter::power_strip_info &info, QWidget *parent = nullptr);
    ~PowerStripListItem();

    auto configure(const sokketter::power_strip_info &info) -> void;
    auto info() const -> const sokketter::power_strip_info &;

    /**
     * @brief updates the connectivity indicator and the address text; re-applies the state only
     * when it actually changed, so that refreshing an unchanged item does not restyle the LED, but
     * always refreshes the "available at" text so that a stored last-known address is not shown for
     * a device that went offline.
     */
    auto set_state(const bool is_on) const -> void;

    /**
     * @brief last connectivity state rendered by set_state; empty until the first call.
     */
    auto state() const -> std::optional<bool>;

private:
    Ui::PowerStripListItem *m_ui;
    sokketter::power_strip_info m_info;

    /**
     * @brief last connectivity state rendered by set_state; empty until the first call.
     */
    mutable std::optional<bool> m_state = std::nullopt;

    /**
     * @brief renders the "MODEL, available at ADDRESS" label from the stored snapshot, showing
     * the address only while the device is connected; a rendering detail invoked by set_state().
     */
    auto update_type_n_address_label(bool is_on) const -> void;

    auto event(QEvent *event) -> bool override;
    auto setThemeAccordingToMode() -> void;
};

#endif // POWER_STRIP_LIST_ITEM_H
