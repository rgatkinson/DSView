/*
 * This file is part of the DSView project.
 * DSView is based on PulseView.
 *
 * Copyright (C) 2012 Joel Holdsworth <joel@airwebreathe.org.uk>
 * Copyright (C) 2013 DreamSourceLab <support@dreamsourcelab.com>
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

#include <assert.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <algorithm>
 
#include "analogsnapshot.h"
#include "../dsvdef.h"

using namespace std;

namespace pv {
namespace data {

const int AnalogSnapshot::EnvelopeScalePower = 4;
const int AnalogSnapshot::EnvelopeScaleFactor = 1 << EnvelopeScalePower;
const float AnalogSnapshot::LogEnvelopeScaleFactor =
	logf(EnvelopeScaleFactor);
const uint64_t AnalogSnapshot::EnvelopeDataUnit = 64*1024;	// bytes

AnalogSnapshot::AnalogSnapshot() :
    Snapshot(sizeof(uint16_t), 1, 1)
{
	memset(_envelope_levels, 0, sizeof(_envelope_levels));
    _unit_pitch = 0;
    _data  = NULL; 
}

AnalogSnapshot::~AnalogSnapshot()
{
    free_envelop();
}

void AnalogSnapshot::free_envelop()
{
    for (unsigned int i = 0; i < _channel_num; i++) {
        for(auto &e : _envelope_levels[i]) {
            if (e.samples)
                free(e.samples);
        }
    }
    memset(_envelope_levels, 0, sizeof(_envelope_levels));
}

void AnalogSnapshot::init()
{
    std::lock_guard<std::mutex> lock(_mutex);
    init_all();
}

void AnalogSnapshot::init_all()
{
    _sample_count = 0;
    _ring_sample_count = 0;
    _memory_failed = false;
    _last_ended = true; 

    for (unsigned int i = 0; i < _channel_num; i++) {
        for (unsigned int level = 0; level < ScaleStepCount; level++) {
            _envelope_levels[i][level].length = 0;
            _envelope_levels[i][level].ring_length = 0;
            // fix hang issue, count should not be clear
            //_envelope_levels[i][level].count = 0;
            _envelope_levels[i][level].data_length = 0;
        }
    }
}

void AnalogSnapshot::free_data()
{
    Snapshot::free_data();

    if (_data != NULL){
        free(_data);
        _data = NULL;
    }
}

void AnalogSnapshot::clear()
{
    std::lock_guard<std::mutex> lock(_mutex);
    free_data();
    free_envelop();
    init_all();
}

void AnalogSnapshot::first_payload(const sr_datafeed_analog &analog, uint64_t total_sample_count, GSList *channels)
{
    const uint8_t unit_bytes = (analog.unit_bits + 7) / 8;
    unsigned int channel_num = 0; // The enabled and disabled channels count.

    for (const GSList *l = channels; l; l = l->next) {
        sr_channel *const probe = (sr_channel*)l->data;

        // TODO: data of disabled channels should not be captured.
        if (probe->type == SR_CHANNEL_ANALOG) {
            channel_num ++;
        }
    }

    // These numbers can come from a damaged file.
    bool isOk = total_sample_count > 0
        && unit_bytes > 0 && unit_bytes <= sizeof(uint64_t)
        && channel_num > 0 && channel_num <= DS_MAX_ANALOG_PROBES_NUM
        && total_sample_count <= (SIZE_MAX - sizeof(uint64_t)) / (channel_num * unit_bytes);

    if (isOk && (_data == NULL
        || total_sample_count != _total_sample_count
        || channel_num != _channel_num
        || unit_bytes != _unit_bytes)) {

        std::lock_guard<std::mutex> lock(_mutex);

        free_data();
        free_envelop();

        _total_sample_count = total_sample_count;
        _channel_num = channel_num;
        _unit_bytes = unit_bytes;
        _ring_sample_count = 0;
        _capacity = _total_sample_count * _channel_num * _unit_bytes + sizeof(uint64_t);
        _data = malloc(_capacity);

        if (_data) {
            for (unsigned int i = 0; i < _channel_num; i++) {
                uint64_t envelop_count = _total_sample_count / EnvelopeScaleFactor;
                for (unsigned int level = 0; level < ScaleStepCount; level++) {
                    _envelope_levels[i][level].count = envelop_count;

                    if (envelop_count == 0)
                        break;

                    _envelope_levels[i][level].samples = (EnvelopeSample*)malloc(envelop_count * sizeof(EnvelopeSample));
                    
                    if (!_envelope_levels[i][level].samples) {
                        isOk = false;
                        break;
                    }

                    envelop_count = envelop_count / EnvelopeScaleFactor;
                }
                if (!isOk)
                    break;
            }
        }
        else {
            isOk = false;
        }
    }

    if (isOk) {
        _ch_index.clear();
        _enabled_channel_indexs.clear();

        for (const GSList *l = channels; l; l = l->next) {
            sr_channel *const probe = (sr_channel*)l->data;

            // TODO: get the enabled channel index.
            if (probe->type == SR_CHANNEL_ANALOG) {
                _ch_index.push_back(probe->index);

                if (probe->enabled){
                    _enabled_channel_indexs.push_back(probe->index);
                }
            }
        }

        _memory_failed = false;
        _unit_pitch = 0;
        append_payload(analog);
        _last_ended = false;
    }
    else {
        std::lock_guard<std::mutex> lock(_mutex);
        free_data();
        free_envelop();
        _memory_failed = true;
    }
}

void AnalogSnapshot::append_payload(const sr_datafeed_analog &analog)
{
    std::lock_guard<std::mutex> lock(_mutex);

    if (_data == NULL)
        return;

    uint8_t *data = (uint8_t*)analog.data;
    uint64_t samples = max(analog.num_samples, 0);

    // A packet can have more samples than the whole buffer.
    while (samples > 0) {
        const uint64_t part = min(samples, (uint64_t)_total_sample_count);
        const uint64_t new_samples = append_data(data, part, analog.unit_pitch);

        // Generate the first mip-map from the data
        if (new_samples != 0) // guarantee new samples to compute
            append_payload_to_envelope_levels(new_samples);

        data += part * _unit_bytes * _channel_num;
        samples -= part;
    }
}

// Stores one of every `pitch` samples, and returns how many were stored. `samples` must not be
// more than the buffer holds.
uint64_t AnalogSnapshot::append_data(void *data, uint64_t samples, uint16_t pitch)
{
    int bytes_per_sample = _unit_bytes * _channel_num;
    uint64_t new_samples = 0;

    if (pitch <= 1) {
        new_samples = samples;

        if (_sample_count + samples < _total_sample_count)
            _sample_count += samples;
        else
            _sample_count = _total_sample_count;

        if (_ring_sample_count + samples >= _total_sample_count) {
            memcpy((uint8_t*)_data + _ring_sample_count * bytes_per_sample,
                data, (_total_sample_count - _ring_sample_count) * bytes_per_sample);
            data = (uint8_t*)data + (_total_sample_count - _ring_sample_count) * bytes_per_sample;
            _ring_sample_count = (samples + _ring_sample_count - _total_sample_count) % _total_sample_count;
            memcpy((uint8_t*)_data,
                data, _ring_sample_count * bytes_per_sample);
        } else {
            memcpy((uint8_t*)_data + _ring_sample_count * bytes_per_sample,
                data, samples * bytes_per_sample);
            _ring_sample_count += samples;
        }
    }
    else {
        while(samples--) {
            if (_unit_pitch == 0) {
                if (_sample_count < _total_sample_count)
                    _sample_count++;
                memcpy((uint8_t*)_data + _ring_sample_count * bytes_per_sample,
                    data, bytes_per_sample);
                _ring_sample_count = (_ring_sample_count + 1) % _total_sample_count;
                _unit_pitch = pitch;
                new_samples++;
            }
            data = (uint8_t*)data + bytes_per_sample;
            _unit_pitch--;
        }
    }

    return new_samples;
}

const uint8_t* AnalogSnapshot::get_samples(int64_t start_sample)
{
	assert(start_sample >= 0);
    assert(start_sample < (int64_t)get_sample_count());

    return (uint8_t*)_data + start_sample * _unit_bytes * _channel_num;
}

void AnalogSnapshot::get_value_map(const sr_channel *probe, double &map_min, double &map_max)
{
    if (probe->map_default) {
        // As the drivers do it for SR_CONF_PROBE_MAP_DEFAULT.
        map_max = get_capture_vdiv(probe) * probe->vfactor * DS_CONF_DSO_VDIVS / 2000.0;
        map_min = -map_max;
    }
    else {
        map_min = probe->map_min;
        map_max = probe->map_max;
    }
}

void AnalogSnapshot::get_envelope_section(EnvelopeSection &s,
    uint64_t start, int64_t count, float min_length, int probe_index)
{
    assert(count >= 0);
	assert(min_length > 0);

    const unsigned int min_level = max((int)floorf(logf(min_length) /
            LogEnvelopeScaleFactor) - 1, 0);
    const unsigned int scale_power = (min_level + 1) * EnvelopeScalePower;
	start >>= scale_power;

    s.start = start;
    s.scale = (1 << scale_power);
    s.length = (count >> scale_power);
    s.samples_num = _envelope_levels[probe_index][min_level].length;
    s.samples = _envelope_levels[probe_index][min_level].samples;
}

void AnalogSnapshot::reallocate_envelope(Envelope &e)
{
	const uint64_t new_data_length = ((e.length + EnvelopeDataUnit - 1) /
		EnvelopeDataUnit) * EnvelopeDataUnit;
    if (new_data_length > e.data_length)
	{
		e.data_length = new_data_length;
	}
}

// Computes the entries whose last sample is among the `new_samples` just stored. Their number
// is needed, because the ring position is the same whether no entry is new or all of them are.
void AnalogSnapshot::append_payload_to_envelope_levels(uint64_t new_samples)
{
    const bool wrapped = new_samples > _ring_sample_count;

    int i;
    for (i = 0; i < (int)_channel_num; i++) {
        Envelope &e0 = _envelope_levels[i][0];
        uint64_t prev_length;
        uint64_t new_length;

        // Expand the data buffer to fit the new samples
        e0.length = _sample_count / EnvelopeScaleFactor;
        prev_length = e0.ring_length;
        e0.ring_length = _ring_sample_count / EnvelopeScaleFactor;
        new_length = e0.ring_length + (wrapped ? e0.count : 0) - prev_length;

        // After a wrap, the levels above have to know the new ring position in any case.
        if (new_length == 0 && !wrapped)
            continue;

        //reallocate_envelope(e0);

        // Iterate through the samples to populate the first level mipmap
        const uint64_t src_step = _channel_num * _unit_bytes;
        for (uint64_t j = prev_length; j < prev_length + new_length; j++) {
            const uint64_t index = j < e0.count ? j : j - e0.count;
            const uint8_t *src_ptr = (uint8_t*)_data + index * EnvelopeScaleFactor * src_step + i * _unit_bytes;
            const uint8_t *const end_src_ptr = src_ptr + EnvelopeScaleFactor * src_step;
            EnvelopeSample sub_sample;
            sub_sample.min = *src_ptr;
            sub_sample.max = *src_ptr;
            src_ptr += src_step;
            while(src_ptr != end_src_ptr) {
                sub_sample.min = min(sub_sample.min, *src_ptr);
                sub_sample.max = max(sub_sample.max, *src_ptr);
                src_ptr += src_step;
            }

            e0.samples[index] = sub_sample;
        }

        // Compute higher level mipmaps
        for (unsigned int level = 1; level < ScaleStepCount; level++)
        {
            Envelope &e = _envelope_levels[i][level];
            const Envelope &el = _envelope_levels[i][level-1];

            // Expand the data buffer to fit the new samples
            e.length = el.length / EnvelopeScaleFactor;
            prev_length = e.ring_length;
            e.ring_length = el.ring_length / EnvelopeScaleFactor;
            new_length = e.ring_length + (wrapped ? e.count : 0) - prev_length;

            // Break off if there are no more samples to computed
            if (new_length == 0 && !wrapped)
                break;

            //reallocate_envelope(e);

            // Subsample the level lower level
            for (uint64_t j = prev_length; j < prev_length + new_length; j++) {
                const uint64_t index = j < e.count ? j : j - e.count;
                const EnvelopeSample *src_ptr =
                    el.samples + index * EnvelopeScaleFactor;
                const EnvelopeSample *const end_src_ptr =
                    src_ptr + EnvelopeScaleFactor;

                EnvelopeSample sub_sample = *src_ptr++;
                while (src_ptr != end_src_ptr)
                {
                    sub_sample.min = min(sub_sample.min, src_ptr->min);
                    sub_sample.max = max(sub_sample.max, src_ptr->max);
                    src_ptr++;
                }

                e.samples[index] = sub_sample;
            }
        }
    }
}

int AnalogSnapshot::get_ch_order(int sig_index)
{
    uint16_t order = 0;
    for (auto& iter:_ch_index) {
        if (iter == sig_index)
            break;
        order++;
    }

    if (order >= _ch_index.size())
        return -1;
    else
        return order;
}

int AnalogSnapshot::get_scale_factor()
{
    return EnvelopeScaleFactor;
}

bool AnalogSnapshot::has_data(int index)
{
    for (int iter : _ch_index) {
        if (iter == index)
            return true;
    }
    return false;
}

int AnalogSnapshot::get_block_num()
{
    const uint64_t size = _sample_count * get_unit_bytes() * get_channel_num();
    return (size >> LeafBlockPower) +
           ((size & LeafMask) != 0);
}

uint64_t AnalogSnapshot::get_block_size(int block_index)
{
    assert(block_index < get_block_num());

    if (block_index < get_block_num() - 1) {
        return LeafBlockSamples;
    } else {
        const uint64_t size = _sample_count * get_unit_bytes() * get_channel_num();
        if (size % LeafBlockSamples == 0)
            return LeafBlockSamples;
        else
            return size % LeafBlockSamples;
    }
}

void* AnalogSnapshot::get_data()
{
    return _data;
}

bool AnalogSnapshot::has_enabled_channel(int index)
{

    for (int iter : _enabled_channel_indexs) {
        if (iter == index)
            return true;
    }
    return false; 
}

} // namespace data
} // namespace pv
