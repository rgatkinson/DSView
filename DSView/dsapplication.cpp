/*
 * This file is part of the DSView project.
 * DSView is based on PulseView.
 *
 * Copyright (C) 2016 DreamSourceLab <support@dreamsourcelab.com>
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

#include "dsapplication.h"

#include <QEvent>
#include "pv/log.h"
#include "pv/ui/msgbox.h"
#include "pv/ui/langresource.h"

DSApplication::DSApplication(int &argc, char **argv):
    QApplication(argc, argv)
{
    _is_showing_error = false;
}

bool DSApplication::notify(QObject *receiver_, QEvent *event_)
{
    const bool is_paint = event_->type() == QEvent::Paint;
    QString error;

    try {
        return QApplication::notify(receiver_, event_);
    } catch ( std::exception& e ) {
        error = e.what();
    } catch (...) {
        error = L_S(STR_PAGE_MSG, S_ID(IDS_MSG_UNEXPECTED_ERROR), "An unexpected error occurred");
    }

    dsv_err("Application error: %s", error.toUtf8().data());

    // What can't be painted is painted again when a message box is closed, so the next one
    // would open at once.
    if (is_paint || _is_showing_error)
        return false;

    // An error that keeps repeating itself is shown only once, or the window could not be used.
    if (error != _last_error || !_last_error_time.isValid() || _last_error_time.elapsed() > 10000)
    {
        _is_showing_error = true;
        MsgBox::Show("", L_S(STR_PAGE_MSG, S_ID(IDS_MSG_APPLICATION_ERROR), "Application Error"), error, NULL, NULL);
        _is_showing_error = false;
    }

    _last_error = error;
    _last_error_time.start();
    return false;
}
