#include "SubLabel.h"

SubLabel::SubLabel(QWidget *parent, Qt::WindowFlags f)
    : ElidingLabel(parent, f)
{
    setElideMode(Qt::ElideNone);
}
