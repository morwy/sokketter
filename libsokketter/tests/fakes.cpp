#include "fakes.h"

#include <algorithm>
#include <cstring>
#include <sstream>
#include <variant>

namespace {
    /**
     * @brief the number of USB transfers running right now, over all simulated USB strips.
     */
    std::atomic_int g_usb_transfers_now = 0;

    /**
     * @brief the highest number of USB transfers seen running at the same time.
     */
    std::atomic_int g_usb_transfers_max = 0;

    /**
     * @brief counts one USB transfer for as long as it lives.
     */
    struct usb_transfer_scope
    {
        /**
         * @brief counts the transfer and updates the highest number seen.
         */
        usb_transfer_scope()
        {
            const int now = ++g_usb_transfers_now;
            int seen = g_usb_transfers_max.load();
            while (now > seen && !g_usb_transfers_max.compare_exchange_weak(seen, now)) {}
        }

        /**
         * @brief stops counting the transfer.
         */
        ~usb_transfer_scope()
        {
            --g_usb_transfers_now;
        }
    };

    /**
     * @brief matches a value as kommpot matches an identification field.
     * @param pattern an exact value, a prefix ending in "*", or empty or "*" for anything.
     * @param value the value to check.
     * @return true if the value matches.
     */
    auto wildcard_matches(const std::string &pattern, const std::string &value) -> bool
    {
        if (pattern.empty() || pattern == "*")
        {
            return true;
        }

        if (pattern.back() == '*')
        {
            return value.rfind(pattern.substr(0, pattern.size() - 1), 0) == 0;
        }

        return pattern == value;
    }

    /**
     * @brief a connection to a simulated USB strip, speaking the strips' control transfers.
     */
    class usb_communication : public kommpot::device_communication
    {
    public:
        /**
         * @brief creates a closed connection.
         * @param host the simulated strip.
         */
        explicit usb_communication(std::shared_ptr<fakes::usb_host> host)
            : kommpot::device_communication(identification_of(*host))
            , m_host(std::move(host))
        {}

        /**
         * @brief what a search reports for the strip.
         * @param host the simulated strip.
         * @return the strip's vendor id, product id and port.
         */
        static auto identification_of(const fakes::usb_host &host)
            -> kommpot::usb_device_identification
        {
            kommpot::usb_device_identification identification;
            identification.vendor_id = 0x04b4;
            identification.product_id = host.product_id;
            identification.port = host.port;
            return identification;
        }

        /**
         * @brief opens the connection.
         * @return false while the strip is absent or fail_open is set.
         */
        auto open() -> bool override
        {
            if (m_host->fail_open || !m_host->present)
            {
                return false;
            }
            m_open = true;
            return true;
        }

        /**
         * @brief tells whether the connection is open.
         * @return true while open.
         */
        auto is_open() -> bool override
        {
            return m_open;
        }

        /**
         * @brief closes the connection.
         */
        void close() override
        {
            m_open = false;
        }

        /**
         * @brief the connection's endpoints; the strips' protocols need none.
         * @return an empty list.
         */
        auto endpoints() -> std::vector<kommpot::endpoint_information> override
        {
            return {};
        }

        /**
         * @brief answers a control transfer that reads the serial number or a socket's state.
         * @param configuration the control transfer.
         * @param data receives the five answer bytes.
         * @param size_bytes the size of data; at least five.
         * @return false while closed, while fail_transfer is set, or for an unknown request.
         */
        auto read(const kommpot::transfer_configuration &configuration, void *data,
            size_t size_bytes) -> bool override
        {
            usb_transfer_scope scope;

            const auto *control =
                std::get_if<kommpot::control_transfer_configuration>(&configuration);
            if (control == nullptr || !m_open || m_host->fail_transfer || size_bytes < 5)
            {
                return false;
            }

            auto *bytes = static_cast<uint8_t *>(data);
            if (control->value == 0x0301 && control->request == 0x01)
            {
                std::memcpy(bytes, m_host->serial.data(), 5);
                return true;
            }

            const size_t index = (control->value - 0x0300) / 3;
            const std::lock_guard<std::mutex> lock(m_host->mutex);
            if (index < 1 || index > m_host->states.size())
            {
                return false;
            }
            bytes[1] = m_host->states[index - 1] ? 0x03 : 0x00;
            return true;
        }

        /**
         * @brief records a control transfer that switches a socket, and switches it.
         *
         * Waits while hold_writes is set; otherwise takes a little time, so that transfers of
         * two strips would overlap if they could.
         *
         * @param configuration the control transfer.
         * @param data the five payload bytes.
         * @param size_bytes the size of data; at least five.
         * @return false while closed or while fail_transfer is set.
         */
        auto write(const kommpot::transfer_configuration &configuration, void *data,
            size_t size_bytes) -> bool override
        {
            usb_transfer_scope scope;

            const auto *control =
                std::get_if<kommpot::control_transfer_configuration>(&configuration);
            if (control == nullptr || !m_open || m_host->fail_transfer || size_bytes < 5)
            {
                return false;
            }

            if (m_host->hold_writes)
            {
                ++m_host->writes_waiting;
                while (m_host->hold_writes)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                --m_host->writes_waiting;
            }
            else
            {
                /**
                 * @brief long enough for a second strip's transfer to overlap, if it could.
                 */
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }

            std::array<uint8_t, 5> payload = {};
            std::memcpy(payload.data(), data, 5);

            const std::lock_guard<std::mutex> lock(m_host->mutex);
            m_host->writes.emplace_back(control->value, payload);

            const size_t index = (control->value - 0x0300) / 3;
            if (index >= 1 && index <= m_host->states.size())
            {
                m_host->states[index - 1] = payload[1] == 0x03;
            }
            return true;
        }

        /**
         * @brief describes an error code.
         * @return an empty text: the fakes have no error codes.
         */
        auto get_error_string(const uint32_t &) const -> std::string override
        {
            return "";
        }

        /**
         * @brief the operating system's handle.
         * @return nullptr: there is none.
         */
        auto native_handle() const -> void * override
        {
            return nullptr;
        }

    private:
        /**
         * @brief the simulated strip.
         */
        std::shared_ptr<fakes::usb_host> m_host;

        /**
         * @brief true while open.
         */
        bool m_open = false;
    };

    /**
     * @brief a connection to a simulated LAN strip, serving its login and status pages.
     */
    class lan_communication : public kommpot::device_communication
    {
    public:
        /**
         * @brief creates a closed connection.
         * @param host the simulated strip.
         * @param address the address the connection goes to.
         */
        lan_communication(std::shared_ptr<fakes::lan_host> host, const std::string &address)
            : kommpot::device_communication(identification_of(*host, address))
            , m_host(std::move(host))
        {}

        /**
         * @brief what a search reports for the strip.
         * @param host the simulated strip.
         * @param address the address the strip was found at.
         * @return the address, the strip's MAC address and port 80.
         */
        static auto identification_of(const fakes::lan_host &host, const std::string &address)
            -> kommpot::http_device_identification
        {
            kommpot::http_device_identification identification;
            identification.address = address;
            identification.mac = host.mac;
            identification.port = 80;
            return identification;
        }

        /**
         * @brief opens the connection.
         * @return false while the strip is absent or fail_open is set.
         */
        auto open() -> bool override
        {
            if (m_host->fail_open || !m_host->present)
            {
                return false;
            }
            m_open = true;
            return true;
        }

        /**
         * @brief tells whether the connection is open.
         * @return true while open.
         */
        auto is_open() -> bool override
        {
            return m_open;
        }

        /**
         * @brief closes the connection.
         */
        void close() override
        {
            m_open = false;
        }

        /**
         * @brief the connection's endpoints; the strips' protocols need none.
         * @return an empty list.
         */
        auto endpoints() -> std::vector<kommpot::endpoint_information> override
        {
            return {};
        }

        /**
         * @brief records an HTTP request and prepares its answer.
         *
         * A login with the right password answers with the status page, a wrong one with the
         * login form; a switch request answers with the status page while logged in.
         *
         * @param configuration the HTTP request.
         * @return false while closed or while fail_requests is set.
         */
        auto write(const kommpot::transfer_configuration &configuration, void *, size_t)
            -> bool override
        {
            const auto *http = std::get_if<kommpot::http_transfer_configuration>(&configuration);
            if (http == nullptr || !m_open)
            {
                return false;
            }

            const std::string method =
                http->type == kommpot::http_transfer_type::POST ? "POST" : "GET";

            const std::lock_guard<std::mutex> lock(m_host->mutex);
            m_host->requests.push_back(method + " " + http->resource_path + " " + http->body);

            if (m_host->fail_requests)
            {
                return false;
            }

            m_response.clear();
            m_position = 0;

            if (http->resource_path == "/login.html" && method == "POST")
            {
                m_logged_in = http->body == "pw=" + m_host->password;
                m_response = m_logged_in ? status_page() : login_page();
                return true;
            }

            if (http->resource_path == "/login.html")
            {
                m_logged_in = false;
                m_response = login_page();
                return true;
            }

            if (http->resource_path == "/" && method == "POST" && m_logged_in)
            {
                const auto &body = http->body; // "cteN=V"
                const size_t index = static_cast<size_t>(body[3] - '0');
                if (index >= 1 && index <= m_host->states.size())
                {
                    m_host->states[index - 1] = body.back() == '1';
                }
                m_response = status_page();
                return true;
            }

            m_response = login_page();
            return true;
        }

        /**
         * @brief hands out the next part of the prepared answer.
         * @param configuration the HTTP request; receives the number of bytes read.
         * @param data receives the bytes.
         * @param size_bytes the size of data.
         * @return false once the whole answer was read.
         */
        auto read(const kommpot::transfer_configuration &configuration, void *data,
            size_t size_bytes) -> bool override
        {
            const auto *http = std::get_if<kommpot::http_transfer_configuration>(&configuration);
            if (http == nullptr || m_position >= m_response.size())
            {
                return false;
            }

            const size_t count = std::min(size_bytes, m_response.size() - m_position);
            std::memcpy(data, m_response.data() + m_position, count);
            m_position += count;
            http->bytes_read = count;
            return true;
        }

        /**
         * @brief describes an error code.
         * @return an empty text: the fakes have no error codes.
         */
        auto get_error_string(const uint32_t &) const -> std::string override
        {
            return "";
        }

        /**
         * @brief the operating system's handle.
         * @return nullptr: there is none.
         */
        auto native_handle() const -> void * override
        {
            return nullptr;
        }

    private:
        /**
         * @brief the simulated strip.
         */
        std::shared_ptr<fakes::lan_host> m_host;

        /**
         * @brief true while open.
         */
        bool m_open = false;

        /**
         * @brief true after a login with the right password, until the next login page.
         */
        bool m_logged_in = false;

        /**
         * @brief the answer to the latest request.
         */
        std::string m_response;

        /**
         * @brief how much of the answer was read.
         */
        size_t m_position = 0;

        /**
         * @brief the status page, with the current socket states.
         * @return the page, containing "sockstates = [...]".
         * @attention called with the host mutex held.
         */
        auto status_page() const -> std::string
        {
            std::ostringstream page;
            page << "<html><script>var sockstates = [";
            for (size_t index = 0; index < m_host->states.size(); ++index)
            {
                page << (index == 0 ? "" : ",") << (m_host->states[index] ? 1 : 0);
            }
            page << "];</script></html>";
            return page.str();
        }

        /**
         * @brief the login page.
         * @return the page, containing the login form.
         */
        static auto login_page() -> std::string
        {
            return "<html><form action=\"/login.html\" method=\"post\"></form></html>";
        }
    };
} // namespace

auto fakes::max_concurrent_usb_transfers() -> int
{
    return g_usb_transfers_max;
}

auto fakes::reset_usb_transfer_statistics() -> void
{
    g_usb_transfers_now = 0;
    g_usb_transfers_max = 0;
}

auto fakes::make_usb_communication(const std::shared_ptr<usb_host> &host)
    -> std::shared_ptr<kommpot::device_communication>
{
    return std::make_shared<usb_communication>(host);
}

auto fakes::make_lan_communication(const std::shared_ptr<lan_host> &host,
    const std::string &address) -> std::shared_ptr<kommpot::device_communication>
{
    return std::make_shared<lan_communication>(host, address);
}

fakes::search::~search()
{
    stop();
}

auto fakes::search::start() -> bool
{
    ++starts;
    const std::lock_guard<std::mutex> lock(m_mutex);
    m_stopping = false;
    m_is_async_running = false;
    return start_result;
}

auto fakes::search::stop() -> void
{
    ++stops;

    std::vector<std::thread> threads;
    {
        /**
         * @brief like kommpot::deinitialize(): a held search is released and finishes.
         */
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_stopping = true;
        m_hold = false;
        threads.swap(m_threads);
    }
    m_cv.notify_all();

    for (auto &thread : threads)
    {
        if (thread.joinable())
        {
            thread.join();
        }
    }
}

auto fakes::search::find(const std::vector<kommpot::device_identification> &identifications)
    -> communications
{
    ++find_calls;

    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (m_hold_blocking && !m_stopping)
        {
            ++blocking_waiting;
            m_cv.notify_all();
            m_cv.wait(lock, [this]() { return !m_hold_blocking || m_stopping; });
            --blocking_waiting;
        }
    }

    return find_matching(identifications);
}

auto fakes::search::find_matching(
    const std::vector<kommpot::device_identification> &identifications) -> communications
{
    communications found;
    for (const auto &identification : identifications)
    {
        if (const auto *usb = std::get_if<kommpot::usb_device_identification>(&identification))
        {
            for (const auto &host : usb_hosts)
            {
                if (host->present && usb->vendor_id == 0x04b4 &&
                    usb->product_id == host->product_id)
                {
                    found.push_back(make_usb_communication(host));
                }
            }
        }

        if (const auto *http = std::get_if<kommpot::http_device_identification>(&identification))
        {
            for (const auto &host : lan_hosts)
            {
                const auto address = host->current_address();
                const bool searched_everywhere = http->address.empty() || http->address == "*";
                if (host->hidden_from_search && searched_everywhere)
                {
                    continue;
                }

                if (host->present && wildcard_matches(http->address, address) &&
                    wildcard_matches(http->mac, host->mac))
                {
                    found.push_back(make_lan_communication(host, address));
                }
            }
        }
    }

    return found;
}

auto fakes::search::find_async(const std::vector<kommpot::device_identification> &identifications,
    kommpot::device_callback device_cb, kommpot::status_callback status_cb) -> void
{
    const std::lock_guard<std::mutex> lock(m_mutex);

    /**
     * @brief like kommpot, a search requested while another one runs is ignored silently.
     */
    if (m_is_async_running)
    {
        ++ignored_async_searches;
        return;
    }
    m_is_async_running = true;

    const bool skips_completion = skip_completion;
    m_threads.emplace_back([this, identifications, device_cb, status_cb, skips_completion]() {
        {
            std::unique_lock<std::mutex> hold_lock(m_mutex);
            ++async_searches;
            m_cv.notify_all();
            m_cv.wait(hold_lock, [this]() { return !m_hold || m_stopping; });
        }

        if (status_cb)
        {
            status_cb(kommpot::enumeration_status::ENUMERATING_HTTP_DEVICES);
        }

        ++find_calls;
        auto found = find_matching(identifications);
        if (device_cb)
        {
            device_cb(found);
        }

        /**
         * @brief a search that skips its completion behaves like a kommpot search that never
         * ends: it keeps the fake busy until stop().
         */
        if (skips_completion)
        {
            return;
        }

        if (status_cb)
        {
            status_cb(kommpot::enumeration_status::COMPLETED);
        }

        /**
         * @attention like kommpot, the search ends only after it reported COMPLETED; a search
         * requested in between is ignored. hold_after_completion() keeps that window open.
         */
        std::unique_lock<std::mutex> end_lock(m_mutex);
        m_cv.wait(end_lock, [this]() { return !m_hold_after_completion || m_stopping; });
        m_is_async_running = false;
    });
}

auto fakes::search::hold_blocking(bool hold) -> void
{
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_hold_blocking = hold;
    }
    m_cv.notify_all();
}

auto fakes::search::hold_after_completion(bool hold) -> void
{
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_hold_after_completion = hold;
    }
    m_cv.notify_all();
}

auto fakes::search::hold_async(bool hold) -> void
{
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_hold = hold;
    }
    m_cv.notify_all();
}

auto fakes::search::wait_for_async_searches(int count, std::chrono::milliseconds timeout) -> bool
{
    std::unique_lock<std::mutex> lock(m_mutex);
    return m_cv.wait_for(lock, timeout, [this, count]() { return async_searches >= count; });
}
