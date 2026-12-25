#ifndef SUB_LABEL_H
#define SUB_LABEL_H

#pragma once

#include <ElidingLabel.h>

/**
 * @brief secondary (greyed) text. Does not elide by default, so it behaves like a QLabel;
 * call setElideMode() on an instance that has to fit a narrow row.
 */
class SubLabel : public ElidingLabel
{
    Q_OBJECT

public:
    SubLabel(QWidget *parent = Q_NULLPTR, Qt::WindowFlags f = Qt::WindowFlags());
};

#endif // SUB_LABEL_H
