#include "ElidingLabel.h"

#include <QEvent>
#include <QFontMetrics>
#include <QTextDocument>

#include <algorithm>
#include <cmath>

ElidingLabel::ElidingLabel(QWidget *parent, Qt::WindowFlags f)
    : QLabel(parent, f)
{}

void ElidingLabel::setText(const QString &text)
{
    m_text = text;
    updateElidedText();
    updateGeometry();
}

void ElidingLabel::clear()
{
    setText(QString());
}

auto ElidingLabel::fullText() const -> QString
{
    return m_text;
}

auto ElidingLabel::setElideMode(Qt::TextElideMode mode) -> void
{
    m_elide_mode = mode;
    updateElidedText();
    updateGeometry();
}

auto ElidingLabel::setTextTemplate(const QString &text_template) -> void
{
    m_template = text_template;
    updateElidedText();
    updateGeometry();
}

auto ElidingLabel::sizeHint() const -> QSize
{
    if (!is_eliding())
    {
        return QLabel::sizeHint();
    }

    /**
     * Prefer the width of the whole text, so that the label is not shortened while there is room.
     */
    const int width =
        template_width() + fontMetrics().horizontalAdvance(m_text) + horizontal_padding();
    return QSize(width, QLabel::sizeHint().height());
}

auto ElidingLabel::minimumSizeHint() const -> QSize
{
    if (!is_eliding())
    {
        return QLabel::minimumSizeHint();
    }

    /**
     * Any width is acceptable, the text is shortened to it; keep the height of one line.
     */
    return QSize(0, QLabel::minimumSizeHint().height());
}

void ElidingLabel::resizeEvent(QResizeEvent *event)
{
    updateElidedText();
    QLabel::resizeEvent(event);
}

auto ElidingLabel::event(QEvent *event) -> bool
{
    /**
     * A tooltip set by others is kept as it is; clearing it hands the tooltip back to the label.
     */
    if (event->type() == QEvent::ToolTipChange && !m_is_setting_tooltip)
    {
        m_has_external_tooltip = !toolTip().isEmpty();
    }

    return QLabel::event(event);
}

void ElidingLabel::changeEvent(QEvent *event)
{
    QLabel::changeEvent(event);

    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
    {
        updateElidedText();
        updateGeometry();
    }
}

auto ElidingLabel::is_eliding() const -> bool
{
    return m_elide_mode != Qt::ElideNone;
}

auto ElidingLabel::template_width() const -> int
{
    if (m_template.isEmpty())
    {
        return 0;
    }

    QTextDocument document;
    document.setDefaultFont(font());
    document.setDocumentMargin(0);

    /**
     * Measure with a stand-in character in place of the text and subtract it: without it,
     * Markdown and HTML drop the whitespace in front of the text, e.g. in "**Socket 1**: %1".
     */
    const QString stand_in = QStringLiteral("x");
    const QString with_stand_in = m_template.arg(stand_in);
    switch (textFormat())
    {
    case Qt::MarkdownText:
        document.setMarkdown(with_stand_in);
        break;
    case Qt::RichText:
        document.setHtml(with_stand_in);
        break;
    default:
        document.setPlainText(with_stand_in);
        break;
    }

    const int width = static_cast<int>(std::ceil(document.idealWidth())) -
                      fontMetrics().horizontalAdvance(stand_in);
    return std::max(0, width);
}

auto ElidingLabel::horizontal_padding() const -> int
{
    const auto margins = contentsMargins();
    return margins.left() + margins.right() + 2 * margin() + 2 * std::max(0, indent());
}

auto ElidingLabel::compose(const QString &text) const -> QString
{
    return m_template.isEmpty() ? text : m_template.arg(text);
}

void ElidingLabel::updateElidedText()
{
    if (!is_eliding())
    {
        QLabel::setText(compose(m_text));
        set_own_tooltip(QString());
        return;
    }

    const int available = std::max(0, width() - horizontal_padding() - template_width());
    const QString elided = fontMetrics().elidedText(m_text, m_elide_mode, available);
    QLabel::setText(compose(elided));

    /**
     * While the text is shortened, show all of it as the tooltip.
     */
    set_own_tooltip(elided != m_text ? m_text : QString());
}

void ElidingLabel::set_own_tooltip(const QString &tooltip)
{
    if (m_has_external_tooltip || toolTip() == tooltip)
    {
        return;
    }

    m_is_setting_tooltip = true;
    setToolTip(tooltip);
    m_is_setting_tooltip = false;
}
