#include "DeviceEditForm.h"
#include "ui_DeviceEditForm.h"

DeviceEditForm::DeviceEditForm(const sokketter::power_strip_settings &settings, QWidget *parent)
    : QWidget(parent)
    , m_ui(new Ui::DeviceEditForm)
{
    m_ui->setupUi(this);

    m_ui->device_name_line_edit->setText(QString::fromStdString(settings.name));
    m_ui->device_description_line_edit->setText(QString::fromStdString(settings.description));
}

DeviceEditForm::~DeviceEditForm()
{
    delete m_ui;
}

auto DeviceEditForm::name() const -> std::string
{
    return m_ui->device_name_line_edit->text().toStdString();
}

auto DeviceEditForm::description() const -> std::string
{
    return m_ui->device_description_line_edit->text().toStdString();
}
