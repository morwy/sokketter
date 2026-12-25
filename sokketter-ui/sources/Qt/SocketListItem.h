#ifndef SOCKETLISTITEM_H
#define SOCKETLISTITEM_H

#pragma once

#include <libsokketter.h>

#include <QDebug>
#include <QWidget>

#include <optional>

class QPushButton;

namespace Ui {
    class SocketListItem;
}

class SocketListItem : public QWidget
{
    Q_OBJECT

public:
    explicit SocketListItem(const sokketter::power_strip_configuration &power_strip,
        const sokketter::socket_configuration &socket, const size_t &socket_index,
        QWidget *parent = nullptr);
    ~SocketListItem();

    auto power_strip_configuration() const -> const sokketter::power_strip_configuration &;
    auto socket_configuration() const -> const sokketter::socket_configuration &;
    auto socket_index() const -> const size_t &;

    /**
     * @brief renders the power state of the socket.
     * @param is_on true if powered on, false if powered off, std::nullopt if the state could not be
     * read: the socket is then shown as unknown, never as off, since it may be powered.
     */
    auto set_state(const std::optional<bool> &is_on) const -> void;

    /**
     * @brief last power state rendered by set_state; empty until the state was first read and
     * after a failed read.
     */
    auto state() const -> std::optional<bool>;

    /**
     * @brief the button that power-cycles the socket; hidden unless a reset time is configured.
     */
    auto reset_button() const -> const QPushButton *;

    auto toggle_reset_button_state(const bool is_enabled) -> void;

signals:
    auto configurableResetRequested(SocketListItem *object) -> void;

private slots:
    auto onResetButtonClicked(bool checked) -> void;

private:
    Ui::SocketListItem *m_ui;
    const sokketter::power_strip_configuration m_power_strip;
    const sokketter::socket_configuration m_socket;
    const size_t m_socket_index;
    mutable std::optional<bool> m_state = std::nullopt;

    auto event(QEvent *event) -> bool override;
    auto setThemeAccordingToMode() -> void;
};

Q_DECLARE_METATYPE(SocketListItem)

#endif // SOCKET_LIST_ITEM_H
