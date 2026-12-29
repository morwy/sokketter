#include <mcp_ui_common.h>

#include <mcp_server.h>

#include <QMessageBox>
#include <QRegularExpression>

#include <cmath>
#include <cstdint>
#include <limits>

namespace mcp_ui {
    auto to_std(const QString &text) -> std::string
    {
        return text.toStdString();
    }

    auto text_content(const std::string &text) -> json
    {
        return json{{"type", "text"}, {"text", text}};
    }

    /**
     * @brief serializes structured tool output compactly: the reader is a model, for which
     * indentation only costs tokens (pretty-printing roughly doubled the size of a state dump).
     */
    auto json_content(const json &value) -> json
    {
        return json::array(
            {text_content(value.dump(-1, ' ', false, json::error_handler_t::replace))});
    }

    /**
     * @brief strips mnemonic ampersands so that "&Yes" matches "Yes".
     */
    auto plain_button_text(const QString &text) -> QString
    {
        QString result = text;
        result.remove(QRegularExpression(QStringLiteral("&(?!&)")));
        return result.trimmed();
    }

    auto dialog_label(const QWidget *dialog) -> std::string
    {
        if (!dialog->windowTitle().isEmpty())
        {
            return to_std(dialog->windowTitle());
        }

        if (!dialog->objectName().isEmpty())
        {
            return to_std(dialog->objectName());
        }

        if (const auto *message_box = qobject_cast<const QMessageBox *>(dialog))
        {
            constexpr qsizetype max_length = 60;
            auto line = message_box->text().section(QLatin1Char('\n'), 0, 0).trimmed();
            if (line.size() > max_length)
            {
                line = line.left(max_length - 3) + QStringLiteral("...");
            }

            return to_std(line);
        }

        return dialog->metaObject()->className();
    }

    auto optional_string(const json &arguments, const char *key) -> std::optional<std::string>
    {
        if (!arguments.contains(key) || arguments[key].is_null())
        {
            return std::nullopt;
        }

        return arguments[key].get<std::string>();
    }

    /**
     * @brief an integer argument, read strictly. The JSON library's own conversion turns 1.9 and
     * true into 1 and wraps 4294967296 to 0, so a wrong 'row' would click a different row than
     * asked for, which on the socket list switches a different socket. Whole floats such as 2.0
     * are accepted, as JSON Schema counts them as integers.
     */
    auto optional_int(const json &arguments, const char *key) -> std::optional<int>
    {
        const auto it = arguments.find(key);
        if (it == arguments.end() || it->is_null())
        {
            return std::nullopt;
        }

        const auto out_of_range = [key]() {
            return mcp_tool_error("'" + std::string(key) + "' is out of range.");
        };

        if (it->is_number_unsigned())
        {
            const auto value = it->get<std::uint64_t>();
            if (value > static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
            {
                throw out_of_range();
            }

            return static_cast<int>(value);
        }

        if (it->is_number_integer())
        {
            const auto value = it->get<std::int64_t>();
            if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max())
            {
                throw out_of_range();
            }

            return static_cast<int>(value);
        }

        if (it->is_number_float())
        {
            const auto value = it->get<double>();
            if (std::isfinite(value) && std::trunc(value) == value)
            {
                if (value < std::numeric_limits<int>::min() ||
                    value > std::numeric_limits<int>::max())
                {
                    throw out_of_range();
                }

                return static_cast<int>(value);
            }
        }

        throw mcp_tool_error("'" + std::string(key) + "' must be an integer.");
    }
} // namespace mcp_ui
