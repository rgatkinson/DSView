/*
 * This file is part of the DSView project.
 * DSView is based on PulseView.
 *
 * Copyright (C) 2022 DreamSourceLab <support@dreamsourcelab.com>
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

#include "keywordlineedit.h"
#include <QHBoxLayout>
#include <QTimer>
#include <QSpinBox>
#include <QIntValidator>
#include <limits.h>
#include "../config/appconfig.h"
#include "../ui/langresource.h"
#include "../log.h"
#include "../dsvdef.h"

namespace{
    // Accepts digits and a sign. When the editing ends with an empty text, or with nothing but
    // a sign, the number in use comes back.
    class NumberValidator : public QIntValidator
    {
    public:
        explicit NumberValidator(KeyLineEdit *edit)
            :QIntValidator(edit)
        {
            _edit = edit;

            // The separators between thousands would make the text unreadable for toInt().
            QLocale lc(QLocale::C);
            lc.setNumberOptions(QLocale::OmitGroupSeparator | QLocale::RejectGroupSeparator);
            setLocale(lc);
        }

        void fixup(QString &input) const override
        {
            input = QString::number(_edit->value());
        }

    private:
        KeyLineEdit *_edit;
    };
}

KeywordLineEdit::KeywordLineEdit(QWidget *parent, IKeywordActive *active)
:QLineEdit(parent)
{ 
    _bText = false;
    _active = active;
    this->ResetText();
}

void KeywordLineEdit::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton && _active != NULL){          
        _active->BeginEditKeyword();
    } 
    QLineEdit::mousePressEvent(e); 
}

void KeywordLineEdit::ResetText()
{ 
    if (_bText){
        return;         
    }

    this->setText(L_S(STR_PAGE_DLG, S_ID(IDS_DLG_KEY_DECODER_SEARCH), "Decoder search..."));
}

void KeywordLineEdit::SetInputText(QString text)
{
    _bText = true;
    this->setText(text);
}

//---------KeyLineEdit
KeyLineEdit::KeyLineEdit(QWidget *parent)
    :KeyLineEdit("", parent)
{   
}

KeyLineEdit::KeyLineEdit(const QString &text, QWidget *parent)
    :QLineEdit(text, parent)
{
    _min = 0;
    _max = 0;
    _is_number_mode = false;
    _is_spin_mode = false;
    _last_value = 0;
    _number_validator = NULL;

    connect(this, SIGNAL(textEdited(const QString&)), this, SLOT(onTextEdited(const QString&)));
    connect(this, SIGNAL(editingFinished()), this, SLOT(endInput()));
}

// Every change by the user comes here, also one by Backspace, paste or undo, and is in use at
// once. Only an empty text, and a number below the range, wait for endInput(): replacing the
// first digit of 10, for example, begins with a 0.
void KeyLineEdit::onTextEdited(const QString &text)
{
    bool ok = false;
    qlonglong v = text.toLongLong(&ok);

    if (_is_number_mode && ok && v >= limit_value(v)){
        use_value(limit_value(v));
    }
}

// Completes the text when the editing ends. Where the number is needed earlier, while the user
// may still be typing, it has to be called first.
void KeyLineEdit::endInput()
{
    if (_is_number_mode){
        use_value(value());
        show_value();
    }
}

void KeyLineEdit::use_value(int v)
{
    int old_value = _last_value;
    setValue(v);

    if (_last_value != old_value){
        valueChanged(_last_value);
    }
}

void KeyLineEdit::show_value()
{
    QString new_text = QString::number(_last_value);

    if (new_text != this->text())
    {
        // The user may be typing, so the cursor stays in front of the same digits.
        int behind = this->text().length() - this->cursorPosition();
        this->setText(new_text);
        this->setCursorPosition(new_text.length() - behind);
    }
}

int KeyLineEdit::limit_value(qlonglong v)
{
    const bool have_range = _min != 0 || _max != 0;
    const int min = have_range ? _min : INT_MIN;
    const int max = have_range ? _max : INT_MAX;

    if (v < min){
        return min;
    }
    return v > max ? max : (int)v;
}

void KeyLineEdit::wheelEvent(QWheelEvent *event)
{  
    if (_is_number_mode && _is_spin_mode)
    {
        QString new_text = text();

        if (new_text != "")
        {
            int old_v = value();
            int v = old_v;

            int delta = 0;

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            int anglex = event->angleDelta().x();
            int angley = event->angleDelta().y();

            if (anglex == 0 || ABS_VAL(angley) >= ABS_VAL(anglex)){
                delta = angley;
            }
#else
            if (event->orientation() == Qt::Vertical){
                delta = event->delta();
            }
#endif

            if (delta > 0){
                v = limit_value((qlonglong)v + 1);
            }
            else if (delta < 0){
                v = limit_value((qlonglong)v - 1);
            }
            
            if (v != old_v){
                setValue(v);
                valueChanged(v);
            }
        } 

        event->accept();
        return;
    } 

    QLineEdit::wheelEvent(event);
}

void KeyLineEdit::setValue(int v)
{   
    _is_number_mode = true;
    _last_value = limit_value(v);

    // Leaves a text like 00 as it is, which appears when the first digit of 100 is replaced.
    bool ok = false;
    if (this->text().toLongLong(&ok) != _last_value || !ok){
        show_value();
    }
}

int KeyLineEdit::value()
{
    assert(_is_number_mode);

    bool ok = false;
    int v = this->text().toInt(&ok);
    return limit_value(ok ? v : _last_value);
}

void KeyLineEdit::setRange(int min, int max)
{
    _max = max;
    _min = min; 
    _is_spin_mode = true;
    set_number_mode(true);
}

void KeyLineEdit::set_number_mode(bool isNumberMode)
{
    _is_number_mode = isNumberMode;

    if (_is_number_mode){
        if (_number_validator == NULL){
            _number_validator = new NumberValidator(this);
        }
        setValidator(_number_validator);
    }
    else{
        setValidator(NULL);
    }
}

//---------PopupLineEditInput
PopupLineEditInput::PopupLineEditInput(QWidget *parent)
    :QDialog(parent)
{  
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint | Qt::WindowSystemMenuHint);
    _line = NULL;
    _move_timer = NULL;
 
    QHBoxLayout *lay = new QHBoxLayout();
    lay->setContentsMargins(0,0,0,0);
    _textInput = new KeyLineEdit(this);
    lay->addWidget(_textInput);
    this->setLayout(lay);

    QFont font = this->font();
    font.setPointSizeF(AppConfig::Instance().appOptions.fontSize);
    _textInput->setFont(font);

    connect(_textInput, &QLineEdit::returnPressed, [=]() {
        InputRelease();        
    });
}

void PopupLineEditInput::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::ActivationChange){
        if (this->isActiveWindow() == false){
            InputRelease();
            return;
        }
    }

    QWidget::changeEvent(event);
}

void PopupLineEditInput::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape){
        _textInput->setText(_old_text);
        _textInput->endInput();
        InputRelease();
        return;
    }

    QDialog::keyPressEvent(event);
}

void PopupLineEditInput::InputRelease()
{
    sig_inputEnd(_textInput->text());
    this->close();
    this->deleteLater();

    if (_move_timer != NULL){
        _move_timer->stop();
    }
}

void PopupLineEditInput::onCheckPositionTimeout()
{
    if (_line != NULL){
        QPoint p1 = _line->pos();
        QPoint p2 = _line->mapToGlobal(p1);
        int x = p2.x() - p1.x();
        int y = p2.y() - p1.y();

        QPoint p = this->pos();
        if (p.x() != x || p.y() != y){
            this->move(x, y);
        }       
    }
}

void PopupLineEditInput::Popup(QWidget *editline)
{
    assert(editline);
    _line = editline;
    _old_text = _textInput->text();

    _textInput->setFixedSize(editline->size());
    this->setFixedSize(editline->size());

    QPoint pt = mapToGlobal(editline->rect().bottomLeft());    

    QPoint p1 = editline->pos();
    QPoint p2 = editline->mapToGlobal(p1);
    int x = p2.x() - p1.x();
    int y = p2.y() - p1.y();
    this->move(x, y);

    _textInput->setFocus(); 
    _textInput->setCursorPosition(_textInput->text().length());

    _move_timer = new QTimer(this);
    _move_timer->setInterval(100);

    connect(_move_timer, SIGNAL(timeout()), this, SLOT(onCheckPositionTimeout()));
    _move_timer->start();

    this->show();
}

//---------PopupLineEdit
 PopupLineEdit::PopupLineEdit(QWidget *parent)
    :PopupLineEdit("", parent)
{
}

PopupLineEdit::PopupLineEdit(const QString &text, QWidget *parent)
    :KeyLineEdit(text, parent)
{
    _is_number_mode = false;
    _is_instant = false;
    _popup_input = NULL;
    _min = 0;
    _max = 0;
}

void PopupLineEdit::mousePressEvent(QMouseEvent *event)
{
    showPupopInput();
    KeyLineEdit::mousePressEvent(event); 
}

void PopupLineEdit::showPupopInput()
{
#ifdef _WIN32
    if (this->isReadOnly()){
        return;
    }

    PopupLineEditInput *input = new PopupLineEditInput(this);
    auto line = input->GetInput();
 
    QString mask = this->inputMask();
    if (mask != ""){
        line->setInputMask(mask);
    }

    line->setMaxLength(this->maxLength());
    line->setText(this->text());
    line->setFont(this->font());
    line->set_number_mode(_is_number_mode);
   
    if (_is_number_mode){
        if (_max != 0 || _min != 0){
            line->setRange(_min, _max); 
        }        
        line->setValue(value());
    }
    else{
        auto regular = this->validator();
        if (regular != NULL){
            line->setValidator(regular);
        }
    }

    _old_text = this->text();
    _popup_input = input;

    connect(input, SIGNAL(sig_inputEnd(QString)), this, SLOT(onPopupInputEditEnd(QString)));

    if (_is_number_mode){
        connect(line, SIGNAL(valueChanged(int)), this, SLOT(onPopupInputValueChanged(int)));
    }

    input->Popup(this);
#endif
}

void PopupLineEdit::onPopupInputEditEnd(QString text)
{
    _popup_input = NULL;

    this->setText(text);
    endInput();
    this->setFocus();
    this->setCursorPosition(this->text().length());

    if (text != _old_text){
        setModified(true);
        editingFinished();
    }    
}

void PopupLineEdit::onPopupInputValueChanged(int v)
{
    setValue(v);
    valueChanged(v);
}

void PopupLineEdit::show()
{
#ifdef _WIN32
    if (_is_instant){
        showPupopInput();
        return;
    }
#endif

    QLineEdit::show();
}

void PopupLineEdit::hide()
{
    if (_popup_input != NULL){
        _popup_input->input_close();
        _popup_input = NULL;
    }

    QLineEdit::hide();
}

void PopupLineEdit::setRange(int min, int max)
{
    KeyLineEdit::setRange(min, max);

    if (_popup_input != NULL){
        _popup_input->GetInput()->setRange(min, max);
    }
}
