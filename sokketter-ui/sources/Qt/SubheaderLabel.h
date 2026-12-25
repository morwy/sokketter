#ifndef SUBHEADER_LABEL_H
#define SUBHEADER_LABEL_H

#pragma once

#include <ElidingLabel.h>

/**
 * @brief page subtitle. Does not elide by default, so it behaves like a QLabel; call
 * setElideMode() on an instance that has to fit a narrow window.
 */
class SubheaderLabel : public ElidingLabel
{
    Q_OBJECT

public:
    SubheaderLabel(QWidget *parent = Q_NULLPTR, Qt::WindowFlags f = Qt::WindowFlags());
};

#endif // SUBHEADER_LABEL_H
