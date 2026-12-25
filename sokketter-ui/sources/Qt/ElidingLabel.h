#ifndef ELIDINGLABEL_H
#define ELIDINGLABEL_H

#pragma once

#include <QLabel>

/**
 * @brief a single-line label that shortens its text with an ellipsis to the width it gets,
 * instead of forcing its layout to be at least as wide as the whole text.
 *
 * With the elide mode Qt::ElideNone the label behaves like a plain QLabel (text, size hints,
 * word wrap), so that subclasses can opt in to eliding per instance.
 */
class ElidingLabel : public QLabel
{
    Q_OBJECT

public:
    ElidingLabel(QWidget *parent = Q_NULLPTR, Qt::WindowFlags f = Qt::WindowFlags());

    /**
     * @brief sets the full text; the label shows it shortened to its width, with all of it as
     * the tooltip while it is shortened (unless a tooltip is set from outside).
     */
    void setText(const QString &text);

    /**
     * @brief clears the full text as well; QLabel::clear() alone would leave it in place, and the
     * next resize or style change would show the old text again.
     */
    void clear();

    /**
     * @brief the text as set, before shortening.
     */
    auto fullText() const -> QString;

    /**
     * @brief where the ellipsis goes; Qt::ElideNone turns eliding off. Default: Qt::ElideMiddle.
     */
    auto setElideMode(Qt::TextElideMode mode) -> void;

    /**
     * @brief shows the text inside a template in the label's text format, e.g. "**Socket 1**: %1"
     * with Qt::MarkdownText: only the text that replaces %1 is shortened, the rest is kept.
     * An empty template (default) shows the text alone.
     */
    auto setTextTemplate(const QString &text_template) -> void;

    auto sizeHint() const -> QSize override;
    auto minimumSizeHint() const -> QSize override;

protected:
    auto event(QEvent *event) -> bool override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    QString m_text;
    QString m_template;
    Qt::TextElideMode m_elide_mode = Qt::ElideMiddle;
    bool m_has_external_tooltip = false;
    bool m_is_setting_tooltip = false;

    auto is_eliding() const -> bool;

    /**
     * @brief rendered width of the template without the text, 0 without a template.
     */
    auto template_width() const -> int;

    auto horizontal_padding() const -> int;

    auto compose(const QString &text) const -> QString;

    void updateElidedText();

    /**
     * @brief sets the label's own tooltip, unless a tooltip was set from outside.
     */
    void set_own_tooltip(const QString &tooltip);
};

#endif // ELIDINGLABEL_H
