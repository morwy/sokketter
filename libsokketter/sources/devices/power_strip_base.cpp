#include "power_strip_base.h"

#include <logging.h>
#include <spdlog/spdlog.h>

#include <algorithm>

namespace {
    /**
     * @brief tells whether a strip can be used without asking for a password.
     * @param authentication whether the strip needs a login.
     * @param password the stored password.
     * @return true if no login is needed, or a password is stored; false while the
     * authentication type is UNKNOWN.
     */
    auto has_valid_credentials(sokketter::power_strip_authentication_type authentication,
        const std::string &password) -> bool
    {
        switch (authentication)
        {
        case sokketter::power_strip_authentication_type::NONE:
            return true;
        case sokketter::power_strip_authentication_type::PASSWORD_ONLY:
            return !password.empty();
        case sokketter::power_strip_authentication_type::UNKNOWN:
        default:
            return false;
        }
    }
} // namespace

power_strip_base::power_strip_base(const power_strip_model &model, persist_function persist)
    : m_model(model)
    , m_persist(std::move(persist))
    , m_sockets(model.socket_count)
{
    m_state.authentication = model.authentication;
}

bool power_strip_base::initialize(std::shared_ptr<kommpot::device_communication> communication)
{
    if (communication == nullptr)
    {
        return false;
    }

    const std::lock_guard<std::mutex> state_lock(m_state_mutex);

    m_communication = communication;

    return true;
}

auto power_strip_base::restore(const stored_power_strip &record) -> void
{
    update_state([&record](strip_state &state) {
        state.id = record.id;
        state.address = record.address;
        state.name = record.settings.name;
        state.description = record.settings.description;
        state.password = record.password;

        /**
         * @attention backwards compatibility: if the authentication type is unknown, it means that
         * the power strip was saved before the authentication type was introduced, so the model's
         * default applies.
         */
        if (record.authentication != sokketter::power_strip_authentication_type::UNKNOWN)
        {
            state.authentication = record.authentication;
        }
    });

    if (record.settings.sockets.empty())
    {
        SPDLOG_LOGGER_ERROR(
            SOKKETTER_LOGGER, "{}: Saved socket configuration is empty!", this->to_string());
        return;
    }

    const std::lock_guard<std::mutex> state_lock(m_state_mutex);

    const size_t common_sockets = std::min(m_sockets.size(), record.settings.sockets.size());
    for (size_t index = 0; index < common_sockets; index++)
    {
        m_sockets[index] = record.settings.sockets[index];
    }
}

auto power_strip_base::record() const -> stored_power_strip
{
    const std::lock_guard<std::mutex> state_lock(m_state_mutex);

    stored_power_strip record;
    record.storage_key = m_model.storage_key;
    record.id = m_state.id;
    record.address = m_state.address;
    record.authentication = m_state.authentication;
    record.password = m_state.password;
    record.settings.name = m_state.name;
    record.settings.description = m_state.description;

    record.settings.sockets = m_sockets;

    return record;
}

auto power_strip_base::persist() const -> bool
{
    return m_persist != nullptr && m_persist();
}

auto power_strip_base::model() const -> const power_strip_model &
{
    return m_model;
}

auto power_strip_base::id() const -> std::string
{
    const std::lock_guard<std::mutex> state_lock(m_state_mutex);

    return m_state.id;
}

auto power_strip_base::address() const -> std::string
{
    const std::lock_guard<std::mutex> state_lock(m_state_mutex);

    return m_state.address;
}

auto power_strip_base::is_attached() const -> bool
{
    const std::lock_guard<std::mutex> state_lock(m_state_mutex);

    return m_communication != nullptr;
}

auto power_strip_base::info() const -> sokketter::power_strip_info
{
    sokketter::power_strip_info info;
    info.model = m_model.display_name;
    info.bus = m_model.bus;
    info.is_connected = is_attached();

    const std::lock_guard<std::mutex> state_lock(m_state_mutex);

    info.id = m_state.id;
    info.address = m_state.address;
    info.authentication = m_state.authentication;
    info.has_valid_credentials = has_valid_credentials(m_state.authentication, m_state.password);
    info.settings.name = m_state.name;
    info.settings.description = m_state.description;
    info.settings.sockets = m_sockets;

    return info;
}

auto power_strip_base::apply(const sokketter::power_strip_settings &settings)
    -> sokketter::operation_result
{
    {
        const std::lock_guard<std::mutex> state_lock(m_state_mutex);

        if (settings.sockets.size() != m_sockets.size())
        {
            SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "{}: {} socket settings for {} sockets!",
                m_state.name, settings.sockets.size(), m_sockets.size());
            return sokketter::operation_result::INVALID_SOCKET;
        }

        m_state.name = settings.name;
        m_state.description = settings.description;
        m_sockets = settings.sockets;
    }

    return persist() ? sokketter::operation_result::OK : sokketter::operation_result::NOT_SAVED;
}

auto power_strip_base::log_in(const std::string &password) -> sokketter::operation_result
{
    {
        const std::lock_guard<std::mutex> state_lock(m_state_mutex);

        if (m_state.authentication == sokketter::power_strip_authentication_type::NONE)
        {
            return sokketter::operation_result::NOT_SUPPORTED;
        }
    }

    /**
     * @attention the password is stored only once the device accepted it, so that a rejected one
     * can never be saved.
     */
    const auto result = check_password(password);
    if (result != sokketter::operation_result::OK)
    {
        return result;
    }

    update_state([&password](strip_state &state) { state.password = password; });

    return persist() ? sokketter::operation_result::OK : sokketter::operation_result::NOT_SAVED;
}

auto power_strip_base::log_out() -> sokketter::operation_result
{
    {
        const std::lock_guard<std::mutex> state_lock(m_state_mutex);

        if (m_state.authentication == sokketter::power_strip_authentication_type::NONE ||
            m_state.authentication == sokketter::power_strip_authentication_type::UNKNOWN)
        {
            return sokketter::operation_result::NOT_SUPPORTED;
        }

        m_state.password.clear();
    }

    return persist() ? sokketter::operation_result::OK : sokketter::operation_result::NOT_SAVED;
}

auto power_strip_base::verify_login() -> sokketter::operation_result
{
    std::string stored_password;
    {
        const std::lock_guard<std::mutex> state_lock(m_state_mutex);

        if (m_state.authentication == sokketter::power_strip_authentication_type::NONE)
        {
            return sokketter::operation_result::OK;
        }

        stored_password = m_state.password;
    }

    return check_password(stored_password);
}

auto power_strip_base::power(size_t socket, bool on) -> sokketter::operation_result
{
    if (socket >= m_model.socket_count)
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "{}: socket {} is out of range 0-{}!",
            this->to_string(), socket, m_model.socket_count - 1);
        return sokketter::operation_result::INVALID_SOCKET;
    }

    return write_power(socket, on);
}

auto power_strip_base::toggle(size_t socket) -> sokketter::operation_result
{
    const auto reading = power_state(socket);
    if (reading.result != sokketter::operation_result::OK)
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
            "{}: cannot toggle socket {}: its current state could not be read.", this->to_string(),
            socket);
        return reading.result;
    }

    if (!reading.is_on.has_value())
    {
        return sokketter::operation_result::TRANSFER_FAILED;
    }

    return write_power(socket, !*reading.is_on);
}

auto power_strip_base::power_state(size_t socket) -> sokketter::socket_reading
{
    if (socket >= m_model.socket_count)
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "{}: socket {} is out of range 0-{}!",
            this->to_string(), socket, m_model.socket_count - 1);
        return {sokketter::operation_result::INVALID_SOCKET, std::nullopt};
    }

    return read_power(socket);
}

auto power_strip_base::communication() const -> std::shared_ptr<kommpot::device_communication>
{
    const std::lock_guard<std::mutex> state_lock(m_state_mutex);

    return m_communication;
}

auto power_strip_base::password() const -> std::string
{
    const std::lock_guard<std::mutex> state_lock(m_state_mutex);

    return m_state.password;
}

auto power_strip_base::detach() -> void
{
    const std::lock_guard<std::mutex> state_lock(m_state_mutex);

    /**
     * @brief drops the communication so that the device reports itself as disconnected until the
     * next enumeration reattaches it. The identity and the last known address are kept, so that
     * a stored network device is probed at that address again and searched for when it comes back.
     *
     * @attention RAII: this is a deliberate drop, not a forgotten close(). Dropping the last
     * shared_ptr reference runs kommpot's device_communication destructor, which (for every
     * concrete subclass - ethernet, http, libusb and libftdi) calls close() before releasing the
     * session, so no socket/TLS handle leaks. The session must NOT be closed explicitly here:
     * the destructor does it, and doing it under m_state_mutex would hold that lock across
     * blocking I/O.
     */
    m_communication = nullptr;
}

auto power_strip_base::update_state(const std::function<void(strip_state &)> &update) -> void
{
    const std::lock_guard<std::mutex> state_lock(m_state_mutex);

    update(m_state);
}
