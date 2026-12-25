/*
 * This file is part of the DSView project.
 * DSView is based on PulseView.
 *
 * Copyright (C) 2014 DreamSourceLab <support@dreamsourcelab.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301 USA
 */

#include "dsldial.h"

#include <cassert>
#include <cmath>
#include "../log.h"

namespace pv {
namespace view {

dslDial::dslDial(const uint64_t div, const uint64_t step,
                 const QVector<uint64_t> value, const QVector<QString> unit, bool isMath)
{
    assert(div > 0);
    assert(step > 0);
    assert((uint64_t)value.count() == div);
    assert(unit.count() > 0);
    _is_math = isMath;

    _div = div;
    _step = step;
    _value = value;
    _unit = unit;
    _sel = 0;
    _factor = 1;
    _wheel_shift = 0;
}

dslDial::~dslDial()
{
}

void dslDial::paint(QPainter &p, QRectF dialRect, QColor dialColor, const QPoint pt, QString &pText)
{  
    p.setPen(dialColor);
    p.setBrush(dialColor);

    int dialMarginAngle = 15 * 16;
    int dialStartAngle = 75 * 16;
    int dialSpanAngle = -150 * 16;

    // draw dial arc
    p.drawArc(dialRect, dialStartAngle + dialMarginAngle,
              dialSpanAngle - dialMarginAngle * 2);
    // draw ticks
    p.save();
    p.translate(dialRect.center());
    p.rotate(270 - dialStartAngle/16);
    // draw pointer
    p.rotate(-dialSpanAngle/16.0/(_div-1)*_sel);
    p.drawEllipse(-3, -3, 6, 6);
    p.drawLine(3, 0, 0, dialRect.width()/2-3);
    p.drawLine(-3, 0, 0, dialRect.width()/2-3);
    p.rotate(+dialSpanAngle/16.0/(_div-1)*_sel);
    for (uint64_t i = 0; i < _div; i++) {
        // draw major ticks
        p.drawLine(0, dialRect.width()/2+3, 0, dialRect.width()/2+8);
        // draw minor ticks
        for (uint64_t j = 0; (j < 5) && (i < _div - 1); j++) {
            p.drawLine(0, dialRect.width()/2+3, 0, dialRect.width()/2+5);
            p.rotate(-dialSpanAngle/16/5.0/(_div-1));
        }
    }
    p.restore();
    // draw value

    if (_is_math)
    {
        int bbb = 0;
        bbb++;
    }

    auto factor = get_factor();
    auto value = _value[_sel];
    uint64_t displayValue = value  * factor;
    int displayIndex = 0;

    // The last unit takes all larger values: the factor can come from a file.
    while(displayValue / _step >= 1 && displayIndex + 1 < _unit.count()) {
        displayValue = displayValue / _step; 
        displayIndex++;
    }
   
    pText = QString::number(displayValue) + _unit[displayIndex] + "/div";

    // draw +/-
    if (dialRect.contains(pt) && pt.x() > dialRect.center().x()) {
        const int arcInc = 12;
        const QRectF hoverRect = QRectF(dialRect.left()-arcInc, dialRect.top()-arcInc,
                                        dialRect.width()+arcInc*2, dialRect.height()+arcInc*2);
        p.drawArc(hoverRect, dialStartAngle + dialSpanAngle/4, dialSpanAngle/2);
        p.save();
        p.translate(hoverRect.center());
        const bool inc = pt.y() > dialRect.center().y();
        if (inc)
            p.rotate(270-(dialStartAngle/16 + dialSpanAngle/16/4 + dialSpanAngle/16/2));
        else
            p.rotate(270-(dialStartAngle/16 + dialSpanAngle/16/4));
        p.drawLine(0, hoverRect.width()/2,
                   inc ? 10 : -10, hoverRect.width()/2 + 4);
        p.restore();
    }
}

void dslDial::set_sel(uint64_t sel)
{
    assert(sel < _div);

    _sel = sel;
}

uint64_t dslDial::get_sel()
{
    return _sel;
}

uint64_t dslDial::get_count()
{
    return _div;
}

bool dslDial::isMin()
{
    if(_sel == 0)
        return true;
    else
        return false;
}

bool dslDial::isMax()
{
    if(_sel == _div - 1)
        return true;
    else
        return false;
}

uint64_t dslDial::get_min()
{
    return _value[0];
}

uint64_t dslDial::get_max()
{
    return _value[_div-1];
}

uint64_t dslDial::get_value()
{    
    if (_sel >= (uint64_t)_value.count()){
        assert(false);
    }

    return _value[_sel];
}

uint64_t dslDial::get_value(uint64_t i)
{
    assert(i < _div);
    return _value[i];
}

void dslDial::set_value(uint64_t value)
{
    // A value from a file may not be on the dial. The nearest one is the best there is.
    _sel = 0;
    for (uint64_t i = 1; i < _div; i++) {
        const uint64_t cur_diff = value > _value[_sel] ? value - _value[_sel] : _value[_sel] - value;
        const uint64_t diff = value > _value[i] ? value - _value[i] : _value[i] - value;
        if (diff < cur_diff)
            _sel = i;
    }
}

void dslDial::set_factor(uint64_t factor)
{   
    if (factor == 0)
        factor = 1;
    
    if (_factor != factor) {
        _factor = factor;
    }
}

uint64_t dslDial::get_factor()
{
    return _factor;
}

int dslDial::wheel_step(double shift)
{
    // What is left of a turn in the other direction doesn't count.
    if (_wheel_shift * shift < 0)
        _wheel_shift = 0;

    _wheel_shift += shift;

    // A bit less than the 1.5 of a notch, as the sum of its parts is not exact.
    if (_wheel_shift > -1.49 && _wheel_shift < 1.49)
        return 0;

    const int step = _wheel_shift > 0 ? 1 : -1;
    _wheel_shift = 0;
    return step;
}

} // namespace view
} // namespace pv
