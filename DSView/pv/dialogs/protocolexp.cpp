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

#include "protocolexp.h"
  
#include <QFormLayout>
#include <QListWidget>
#include <QFile>
#include <QFileDialog>
#include <QTextStream>
#include <QProgressDialog>
#include <QFuture>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>

#include "../sigsession.h"
#include "../data/decoderstack.h"
#include "../data/decode/row.h"
#include "../data/decode/annotation.h"
#include "../view/decodetrace.h"
#include "../data/decodermodel.h"
#include "../config/appconfig.h"
#include "../dsvdef.h"
#include "../utility/encoding.h"
#include "../utility/path.h"
#include "../log.h"
#include "../ui/langresource.h"
#include "../ui/msgbox.h"
 #include "../utility/formatting.h"

using namespace pv::data::decode;

namespace pv {
namespace dialogs {

// A field with a separator, a quote or a line break goes in quotes, and its quotes are doubled.
static QString csv_field(const QString &text)
{
    if (!text.contains(',') && !text.contains('"') && !text.contains('\n') && !text.contains('\r'))
        return text;

    QString field = text;
    field.replace("\"", "\"\"");
    return "\"" + field + "\"";
}

ProtocolExp::ProtocolExp(QWidget *parent, SigSession *session) :
    DSDialog(parent),
    _session(session),
    _button_box(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
        Qt::Horizontal, this),
    _export_cancel(false)
{
    _format_combobox = new DsComboBox(this);
    //tr
    _format_combobox->addItem("Comma-Separated Values (*.csv)");
    _format_combobox->addItem("Text files (*.txt)");

    _flayout = new QFormLayout();
    _flayout->setVerticalSpacing(5);
    _flayout->setFormAlignment(Qt::AlignLeft);
    _flayout->setLabelAlignment(Qt::AlignLeft);
    _flayout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    _flayout->addRow(new QLabel(L_S(STR_PAGE_DLG, S_ID(IDS_DLG_EXPORT_FORMAT), "Export Format: "), this), _format_combobox);

    pv::data::DecoderModel* decoder_model = _session->get_decoder_model();

    const auto decoder_stack = decoder_model->getDecoderStack();
    if (decoder_stack) {
        int row_index = 0;
        auto rows = decoder_stack->get_rows_lshow();

        for (auto i = rows.begin();i != rows.end(); i++) {
            if ((*i).second) {
                QLabel *row_label = new QLabel((*i).first.title(), this);
                QCheckBox *row_sel = new QCheckBox(this);
                if (row_index == 0) {
                    row_sel->setChecked(true);
                }
                _row_label_list.push_back(row_label);
                _row_sel_list.push_back(row_sel);
                _flayout->addRow(row_label, row_sel);
                row_sel->setProperty("index", row_index);
                row_sel->setProperty("title", (*i).first.title());
                row_index++;
            }
        }
    }

    _layout = new QVBoxLayout();
    _layout->addLayout(_flayout);
    _layout->addWidget(&_button_box);

    layout()->addLayout(_layout);
    setTitle(L_S(STR_PAGE_DLG, S_ID(IDS_DLG_PROTOCOL_EXPORT), "Protocol Export"));

    connect(&_button_box, SIGNAL(accepted()), this, SLOT(onAccept()));
    connect(&_button_box, SIGNAL(rejected()), this, SLOT(reject()));
    connect(_session->device_event_object(), SIGNAL(device_updated()), this, SLOT(reject()));
}

void ProtocolExp::cancel_export()
{
    _export_cancel = true;
}

void ProtocolExp::onAccept()
{
    bool have_row = false;

    for (QCheckBox *row_sel : _row_sel_list)
    {
        if (row_sel->isChecked())
            have_row = true;
    }

    if (_session->have_decoded_result() == false || !have_row)
    {
        QString errMsg = L_S(STR_PAGE_MSG, S_ID(IDS_MSG_NO_DECODED_RESULT), "No data to export");
        MsgBox::Show(errMsg);
        return;
    }
 
    QList<QString> supportedFormats;
    for (int i = _format_combobox->count() - 1; i >= 0; i--)
    {
        supportedFormats.push_back(_format_combobox->itemText(i));
    }

    QString filter;
    for (int i = 0; i < supportedFormats.count(); i++)
    {
        filter.append(supportedFormats[i]);
        if (i < supportedFormats.count() - 1)
            filter.append(";;");
    }

    AppConfig &app = AppConfig::Instance();
    QString default_filter = _format_combobox->currentText();
    QString default_name = app.userHistory.protocolExportPath;

    if (default_name == ""){
        default_name = QDir::home().path();
    }
    default_name += "/decoder-";

    QString dateTimeString = Formatting::DateTimeToString(_session->get_session_time(), TimeStrigFormatType::TIME_STR_FORMAT_SHORT2);
    default_name += "-" + dateTimeString;

    QString file_name = QFileDialog::getSaveFileName(
        this,
        L_S(STR_PAGE_DLG, S_ID(IDS_DLG_EXPORT_DATA), "Export Data"),
        default_name, filter,
        &default_filter);

    // Hidden: the device was changed meanwhile, and the decoder is gone.
    if (file_name == "" || isHidden()){
        return;
    }

    QFileInfo f(file_name);
    QStringList list = default_filter.split('.').last().split(')');
    QString ext = list.first();
    if (f.suffix().compare(ext))
        //tr
        file_name += "." + ext;

    // The worker thread gets copies. A new capture, another device or the user can take away the
    // decoder and its results while it runs.
    std::vector<ExportRowInfo> rows;

    if (!load_rows(rows)){
        return;
    }

    double ns_per_sample = SR_SEC(1) * 1.0 / _session->get_decoder_model()->getDecoderStack()->samplerate();

    QFile file(file_name);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        MsgBox::Show(L_S(STR_PAGE_MSG, S_ID(IDS_MSG_OPEN_FILE_ERROR), "Open file error!"));
        return;
    }

    QString fname = path::GetDirectoryName(file_name);
    if (fname != app.userHistory.protocolExportPath)
    {
        app.userHistory.protocolExportPath = fname;
        app.SaveHistory();
    }

    bool is_complete = false;
    _export_cancel = false;
 
    QFuture<void> future;
    future = QtConcurrent::run([&]{
                    is_complete = save_proc(file, rows, ns_per_sample);
               });

    Qt::WindowFlags flags = Qt::CustomizeWindowHint;
    QProgressDialog dlg(L_S(STR_PAGE_DLG, S_ID(IDS_DLG_EXPORT_PROTOCOL_LIST_RESULT), 
                        "Export Protocol List Result... It can take a while."),
                        L_S(STR_PAGE_DLG, S_ID(IDS_DLG_CANCEL), "Cancel"), 0, 100, this, flags);
    dlg.setWindowModality(Qt::WindowModal);
    dlg.setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint | Qt::WindowSystemMenuHint |
                       Qt::WindowMinimizeButtonHint | Qt::WindowMaximizeButtonHint);

    QFutureWatcher<void> watcher;

    connect(&watcher, SIGNAL(finished()), &dlg, SLOT(cancel()));
    connect(this, SIGNAL(export_progress(int)), &dlg, SLOT(setValue(int)));
    connect(&dlg, SIGNAL(canceled()), this, SLOT(cancel_export()));

    this->hide();
    watcher.setFuture(future);
    dlg.exec();

    future.waitForFinished();   

    if (!is_complete)
    {
        file.remove();

        if (!_export_cancel)
            MsgBox::Show(L_S(STR_PAGE_MSG, S_ID(IDS_MSG_WRITE_FILE_ERROR), "Write file error!"));
    }
}

bool ProtocolExp::load_rows(std::vector<ExportRowInfo> &rows)
{
    for (std::list<QCheckBox *>::const_iterator i = _row_sel_list.begin();
         i != _row_sel_list.end(); i++)
    {
        if ((*i)->isChecked())
        {
            ExportRowInfo row_inf;
            row_inf.title = (*i)->property("title").toString();
            row_inf.row_index = (*i)->property("index").toULongLong();
            row_inf.read_index = 0;
            rows.push_back(row_inf);
        }
    }

    pv::data::DecoderModel *decoder_model = _session->get_decoder_model();
    const auto decoder_stack = decoder_model->getDecoderStack();

    if (decoder_stack == NULL){
        dsv_info("ERROR: There have no decode data row to export.");
        return false;
    }
    
    int fd_row_dex = 0;
    const std::map<const Row, bool> rows_lshow = decoder_stack->get_rows_lshow();
    for (auto it = rows_lshow.begin();it != rows_lshow.end(); it++)
    {
        if ((*it).second)
        {
            for (ExportRowInfo &row_inf : rows) {
                if (row_inf.row_index == fd_row_dex){
                    std::vector<Annotation*> annotations;
                    const auto owner = decoder_stack->get_annotation_subset(annotations, (*it).first,
                                                     0, decoder_stack->sample_count() - 1);
                    row_inf.items.reserve(annotations.size());

                    for (Annotation *ann : annotations) {
                        ExportItem item;
                        item.start_sample = ann->start_sample();
                        item.text = ann->first_text();
                        row_inf.items.push_back(item);
                    }
                    break;
                }
            }      
            fd_row_dex++;
        }
    }

    return true;
}

// Runs in a worker thread. Returns false if the file has not got all rows.
bool ProtocolExp::save_proc(QFile &file, std::vector<ExportRowInfo> &rows, double ns_per_sample)
{
    QTextStream out(&file);
    encoding::set_utf8(out);
    // out.setGenerateByteOrderMark(true); // UTF-8 without BOM
    const int row_num = rows.size();
    uint64_t total_ann_count = 0;

    for (int i=0; i<row_num; i++)
    {
        total_ann_count += (uint64_t)rows[i].items.size();
        sort(rows[i].items.begin(), rows[i].items.end(), compare_ann_index);
    }

    //title
    QString title_str;

    for (int i=0; i<row_num; i++) {
        if (i > 0 && i < row_num){
            title_str.append(",");
        }
        title_str.append(csv_field(rows[i].title));
    }

    out << QString("%1,%2,%3\n")
            .arg("Id")
            .arg("Time[ns]")
            .arg(title_str);

    uint64_t write_row_dex = 0;
    uint64_t write_ann_num = 0;
    uint64_t sample_index = 0;
    uint64_t sample_index1 = 0;

    while (write_ann_num < total_ann_count && !_export_cancel && out.status() == QTextStream::Ok)
    {    
        bool bFirtColumn = true;

        for (int i=0; i<row_num; i++)
        {   
            if (rows[i].read_index >= rows[i].items.size())
                continue;
            
            sample_index1 = rows[i].items[rows[i].read_index].start_sample;

            if (bFirtColumn || sample_index1 < sample_index){
                sample_index = sample_index1;
                bFirtColumn = false;
            }
        }

        QString ann_row_str;

        for (int i=0; i<row_num; i++)
        {   
            if (i > 0 && i < row_num){
                ann_row_str.append(",");
            }

            if (rows[i].read_index >= rows[i].items.size())
                continue;
            
            const ExportItem &item = rows[i].items[rows[i].read_index];

            if (item.start_sample == sample_index){
                ann_row_str.append(csv_field(item.text));
                rows[i].read_index++;
                write_ann_num++;
            }
        }

        write_row_dex++;

        out << QString("%1,%2,%3\n")
                       .arg(QString::number(write_row_dex))
                       .arg(QString::number(sample_index * ns_per_sample, 'f', 2))
                       .arg(ann_row_str);

        emit export_progress(write_ann_num * 100 / total_ann_count);
    }

    out.flush();

    return write_ann_num == total_ann_count && out.status() == QTextStream::Ok && file.flush();
}

bool ProtocolExp::compare_ann_index(const ExportItem &a, const ExportItem &b)
{   
    return a.start_sample < b.start_sample;
}

} // namespace dialogs
} // namespace pv
