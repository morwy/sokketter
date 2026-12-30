#ifndef DEVICE_EDIT_FORM_H
#define DEVICE_EDIT_FORM_H

#pragma once

#include <libsokketter.h>

#include <QWidget>

namespace Ui {
    class DeviceEditForm;
}

class DeviceEditForm : public QWidget
{
    Q_OBJECT

public:
    explicit DeviceEditForm(
        const sokketter::power_strip_settings &settings, QWidget *parent = nullptr);
    ~DeviceEditForm();

    auto name() const -> std::string;
    auto description() const -> std::string;

private:
    Ui::DeviceEditForm *m_ui;
};

#endif // DEVICE_EDIT_FORM_H
