#include "SubheaderLabel.h"

SubheaderLabel::SubheaderLabel(QWidget *parent, Qt::WindowFlags f)
    : ElidingLabel(parent, f)
{
    setElideMode(Qt::ElideNone);
}
