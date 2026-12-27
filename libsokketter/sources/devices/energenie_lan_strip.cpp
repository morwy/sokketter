#include "energenie_lan_strip.h"

#include <array>
#include <sstream>
#include <string>
#include <vector>

energenie_lan_strip::energenie_lan_strip(const power_strip_model &model, persist_function persist)
    : power_strip_base(model, std::move(persist))
{
    SPDLOG_LOGGER_DEBUG(
        SOKKETTER_LOGGER, "{}: constructed object {}.", __FUNCTION__, static_cast<void *>(this));
}

energenie_lan_strip::~energenie_lan_strip()
{
    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "{}: destructed object {}.", this->to_string(),
        static_cast<void *>(this));
}

auto energenie_lan_strip::initialize(std::shared_ptr<kommpot::device_communication> communication)
    -> bool
{
    if (communication == nullptr)
    {
        return false;
    }

    const std::lock_guard<std::mutex> lock(m_communication_mutex);

    const auto &identification_variant = communication->identification();
    const auto *identification =
        std::get_if<kommpot::http_device_identification>(&identification_variant);
    if (identification == nullptr)
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "Provided identification is not HTTP.");
        return false;
    }

    if (!power_strip_base::initialize(communication))
    {
        return false;
    }

    kommpot::http_device_configuration configuration;
    configuration.timeout_ms = HTTP_TIMEOUT_MSECS;
    communication->set_configuration(configuration);

    update_state([&identification](strip_state &state) {
        state.id = identification->mac;
        state.address = identification->address;
    });

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "{}: initialization.", this->to_string());

    return true;
}

auto energenie_lan_strip::check_password(const std::string &password) -> sokketter::operation_result
{
    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "{}: trying to authenticate.", this->to_string());

    const std::lock_guard<std::mutex> lock(m_communication_mutex);

    const auto communication = this->communication();
    if (communication == nullptr)
    {
        return sokketter::operation_result::NOT_CONNECTED;
    }

    const auto result = with_session(communication, password, nullptr);

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "{}: authentication: {}.", this->to_string(),
        result == sokketter::operation_result::OK ? "success" : "failure");

    return result;
}

auto energenie_lan_strip::write_power(size_t socket, bool on) -> sokketter::operation_result
{
    const size_t index = socket + 1;
    const bool is_toggled = on;

    const std::lock_guard<std::mutex> lock(m_communication_mutex);

    const auto communication = this->communication();
    if (communication == nullptr)
    {
        SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
            "{}: skipping powering socket due to disconnected status.", this->to_string(), index);
        return sokketter::operation_result::NOT_CONNECTED;
    }

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "{}: powering socket {} {}.", this->to_string(), index,
        is_toggled ? "on" : "off");

    const auto authentication_password = password();
    if (authentication_password.empty())
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "{}: no password provided for powering socket {}.",
            this->to_string(), index);
        return sokketter::operation_result::PASSWORD_MISSING;
    }

    std::string response = "";
    const auto result = with_session(communication, authentication_password,
        [this, &communication, index, is_toggled, &response](std::string &session_response) {
            const std::string body = "cte" + std::to_string(index) + "=" + (is_toggled ? "1" : "0");
            const bool is_written = request(
                communication, kommpot::http_transfer_type::POST, "/", body, session_response);
            response = session_response;
            return is_written ? sokketter::operation_result::OK
                              : sokketter::operation_result::TRANSFER_FAILED;
        });

    if (result != sokketter::operation_result::OK)
    {
        SPDLOG_LOGGER_ERROR(
            SOKKETTER_LOGGER, "{}: failed powering socket {}.", this->to_string(), index);
        return result;
    }

    /**
     * The device echoes the full socket states in its response, so refresh the cache from it and
     * avoid a follow-up status query. Fall back to the requested state if parsing yields nothing.
     */
    if (!update_states_from_response(response) && index >= 1 && index <= m_socket_states.size())
    {
        m_socket_states[index - 1] = is_toggled;
        m_socket_states_time = std::chrono::steady_clock::now();
    }

    return sokketter::operation_result::OK;
}

auto energenie_lan_strip::read_power(size_t socket) -> sokketter::socket_reading
{
    const size_t index = socket + 1;

    const std::lock_guard<std::mutex> lock(m_communication_mutex);

    const auto communication = this->communication();
    if (communication == nullptr)
    {
        SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
            "{}: skipping checking socket status due to disconnected status.", this->to_string(),
            index);
        return {sokketter::operation_result::NOT_CONNECTED, std::nullopt};
    }

    const bool cache_fresh =
        m_socket_states_valid &&
        (std::chrono::steady_clock::now() - m_socket_states_time) < SOCKET_STATES_CACHE_TTL;

    if (!cache_fresh)
    {
        SPDLOG_LOGGER_DEBUG(
            SOKKETTER_LOGGER, "{}: checking socket {} status.", this->to_string(), index);

        const auto result = refresh_socket_states(communication);
        if (result != sokketter::operation_result::OK)
        {
            SPDLOG_LOGGER_ERROR(
                SOKKETTER_LOGGER, "{}: failed reading socket {} status.", this->to_string(), index);
            return {result, std::nullopt};
        }
    }

    if (index < 1 || index > m_socket_states.size())
    {
        SPDLOG_LOGGER_ERROR(
            SOKKETTER_LOGGER, "{}: socket {} status is not available.", this->to_string(), index);
        return {sokketter::operation_result::INVALID_SOCKET, std::nullopt};
    }

    return {sokketter::operation_result::OK, static_cast<bool>(m_socket_states[index - 1])};
}

auto energenie_lan_strip::refresh_socket_states(
    const std::shared_ptr<kommpot::device_communication> &communication)
    -> sokketter::operation_result
{
    const auto authentication_password = password();
    if (authentication_password.empty())
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "{}: no password provided for reading socket states.",
            this->to_string());
        return sokketter::operation_result::PASSWORD_MISSING;
    }

    std::string response = "";
    const auto result = with_session(
        communication, authentication_password, [&response](std::string &session_response) {
            response = session_response;
            return sokketter::operation_result::OK;
        });

    if (result != sokketter::operation_result::OK)
    {
        return result;
    }

    return update_states_from_response(response) ? sokketter::operation_result::OK
                                                 : sokketter::operation_result::TRANSFER_FAILED;
}

auto energenie_lan_strip::with_session(
    const std::shared_ptr<kommpot::device_communication> &communication,
    const std::string &password, const session_action &action) -> sokketter::operation_result
{
    if (!communication->open())
    {
        SPDLOG_LOGGER_ERROR(
            SOKKETTER_LOGGER, "{}: failed to open the HTTP session.", this->to_string());
        return sokketter::operation_result::UNREACHABLE;
    }

    std::string response = "";
    auto result = login(communication, password, response);
    if (result == sokketter::operation_result::OK && action)
    {
        result = action(response);
    }

    logout(communication);

    communication->close();

    return result;
}

auto energenie_lan_strip::update_states_from_response(const std::string &body) -> bool
{
    const std::vector<bool> states = parse_socket_states(body);
    if (states.empty())
    {
        return false;
    }

    m_socket_states = states;
    m_socket_states_time = std::chrono::steady_clock::now();
    m_socket_states_valid = true;

    return true;
}

auto energenie_lan_strip::request(
    const std::shared_ptr<kommpot::device_communication> &communication,
    const kommpot::http_transfer_type &type, const std::string &resource_path,
    const std::string &body, std::string &response) -> bool
{
    response.clear();

    kommpot::http_transfer_configuration http_configuration;
    http_configuration.type = type;
    http_configuration.resource_path = resource_path;
    http_configuration.body = body;

    if (!body.empty())
    {
        http_configuration.content_type = "application/x-www-form-urlencoded";
    }

    kommpot::transfer_configuration configuration = http_configuration;

    if (!communication->write(configuration, nullptr, 0))
    {
        return false;
    }

    const auto *performed_configuration =
        std::get_if<kommpot::http_transfer_configuration>(&configuration);
    if (performed_configuration == nullptr)
    {
        return false;
    }

    std::array<char, RESPONSE_CHUNK_SIZE_BYTES> chunk = {};
    while (communication->read(configuration, chunk.data(), chunk.size()))
    {
        response.append(chunk.data(), performed_configuration->bytes_read);
    }

    return true;
}

auto energenie_lan_strip::login(const std::shared_ptr<kommpot::device_communication> &communication,
    const std::string &password, std::string &response) -> sokketter::operation_result
{
    if (!request(communication, kommpot::http_transfer_type::POST, "/login.html", "pw=" + password,
            response))
    {
        return sokketter::operation_result::TRANSFER_FAILED;
    }

    const std::string marker = "action=\"/login.html\"";
    const auto marker_position = response.find(marker);
    if (marker_position != std::string::npos)
    {
        /**
         * Authentication failed if login form is present in the response.
         */
        return sokketter::operation_result::PASSWORD_REJECTED;
    }

    return sokketter::operation_result::OK;
}

auto energenie_lan_strip::logout(
    const std::shared_ptr<kommpot::device_communication> &communication) -> void
{
    std::string response = "";
    request(communication, kommpot::http_transfer_type::GET, "/login.html", "", response);
}

auto energenie_lan_strip::parse_socket_states(const std::string &body) -> std::vector<bool>
{
    std::vector<bool> states;

    const std::string marker = "sockstates = ";
    const auto marker_position = body.find(marker);
    if (marker_position == std::string::npos)
    {
        return states;
    }

    const auto open_bracket = body.find('[', marker_position);
    const auto close_bracket = body.find(']', open_bracket);
    if (open_bracket == std::string::npos || close_bracket == std::string::npos)
    {
        return states;
    }

    const std::string list = body.substr(open_bracket + 1, close_bracket - open_bracket - 1);

    std::istringstream stream(list);
    std::string token;
    while (std::getline(stream, token, ','))
    {
        const auto first = token.find_first_not_of(" \t\r\n");
        if (first == std::string::npos)
        {
            continue;
        }
        const auto last = token.find_last_not_of(" \t\r\n");
        states.push_back(token.substr(first, last - first + 1) == "1");
    }

    return states;
}
