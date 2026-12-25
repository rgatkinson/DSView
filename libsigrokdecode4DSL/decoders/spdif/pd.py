##
## This file is part of the libsigrokdecode project.
##
## Copyright (C) 2014 Guenther Wenninger <robin@bitschubbser.org>
## Copyright (C) 2023 DreamSourceLab <support@dreamsourcelab.com>
##
## This program is free software; you can redistribute it and/or modify
## it under the terms of the GNU General Public License as published by
## the Free Software Foundation; either version 2 of the License, or
## (at your option) any later version.
##
## This program is distributed in the hope that it will be useful,
## but WITHOUT ANY WARRANTY; without even the implied warranty of
## MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
## GNU General Public License for more details.
##
## You should have received a copy of the GNU General Public License
## along with this program; if not, see <http://www.gnu.org/licenses/>.
##

#
# 2023/12/19 bug fixed: Aux Data Error
#

import sigrokdecode as srd

class SamplerateError(Exception):
    pass

class Decoder(srd.Decoder):
    api_version = 3
    id = 'spdif'
    name = 'S/PDIF'
    longname = 'Sony/Philips Digital Interface Format'
    desc = 'Serial bus for connecting digital audio devices.'
    license = 'gplv2+'
    inputs = ['logic']
    outputs = []
    tags = ['Audio', 'PC']
    channels = (
        {'id': 'data', 'name': 'Data', 'desc': 'Data line', 'idn':'dec_spdif_chan_data'},
    )
    annotations = (
        ('bitrate', 'Bitrate / baudrate'),
        ('preamble', 'Preamble'),
        ('bits', 'Bits'),
        ('aux', 'Auxillary-audio-databits'),
        ('samples', 'Audio Samples'),
        ('validity', 'Data Valid'),
        ('subcode', 'Subcode data'),
        ('chan_stat', 'Channnel Status'),
        ('parity', 'Parity Bit'),
    )
    annotation_rows = (
        ('info', 'Info', (0, 1, 3, 5, 6, 7, 8)),
        ('bits', 'Bits', (2,)),
        ('samples', 'Samples', (4,)),
    )

    def putx(self, ss, es, data):
        self.put(ss, es, self.out_ann, data)

    def puty(self, data):
        self.put(self.ss_edge, self.samplenum, self.out_ann, data)

    def __init__(self):
        self.reset()

    def reset(self):
        self.state = 'GET FIRST PULSE WIDTH'
        self.ss_edge = None
        self.first_edge = True
        self.samplenum_prev_edge = 0
        self.pulse_width = 0

        self.clocks = []
        self.range1 = 0
        self.range2 = 0

        self.preamble_state = 0
        self.preamble = []
        self.seen_preamble = False
        self.last_preamble = 0

        self.first_one = True
        self.subframe = []
        
        self.temp_pulse_width = []
        self.temp_samplenum = []
        self.firstpramble = True


    def start(self):
        self.out_ann = self.register(srd.OUTPUT_ANN)

    def metadata(self, key, value):
        if key == srd.SRD_CONF_SAMPLERATE:
            self.samplerate = value

    def get_pulse_type(self):
        if self.range1 == 0 or self.range2 == 0:
            return -1
        if self.pulse_width >= self.range2:
            return 2
        elif self.pulse_width >= self.range1:
            return 0
        else:
            return 1

    def find_first_pulse_width(self):
        self.temp_pulse_width.append(self.pulse_width)
        self.temp_samplenum.append(self.samplenum)
        if self.pulse_width != 0:
            self.clocks.append(self.pulse_width)
            self.state = 'GET SECOND PULSE WIDTH'
            
    def is_known_pulse_width(self):
        # Pulses of the same length can differ by one sample.
        for clock in self.clocks:
            if abs(self.pulse_width - clock) <= max(1, clock * 0.3):
                return True
        return False

    def find_second_pulse_width(self):
        self.temp_pulse_width.append(self.pulse_width)
        self.temp_samplenum.append(self.samplenum)
        if not self.is_known_pulse_width():
            self.clocks.append(self.pulse_width)
            self.state = 'GET THIRD PULSE WIDTH'

    def find_third_pulse_width(self):
        self.temp_pulse_width.append(self.pulse_width)
        self.temp_samplenum.append(self.samplenum)

        if self.is_known_pulse_width():
            return

        self.clocks.append(self.pulse_width)
        self.clocks.sort()

        # The pulses of an S/PDIF signal are 1, 2 and 3 units long. If these three
        # are not, there was something else, for example a click before the signal.
        # Start again with the latest pulse. (A pulse width is one sample less than
        # the length of the pulse.)
        unit = (sum(self.clocks) + 3) / 6
        for i in range(3):
            if abs((self.clocks[i] + 1) / unit - (i + 1)) > 0.4:
                self.clocks = []
                self.temp_pulse_width = []
                self.temp_samplenum = []
                self.state = 'GET FIRST PULSE WIDTH'
                self.find_first_pulse_width()
                return

        self.range1 = (self.clocks[0] + self.clocks[1]) / 2
        self.range2 = (self.clocks[1] + self.clocks[2]) / 2

        pulses = list(zip(self.temp_pulse_width, self.temp_samplenum))
        self.temp_pulse_width = []
        self.temp_samplenum = []

        # A bit is 2 units long. The label ends where the first preamble starts.
        length = sum([width + 1 for width, samplenum in pulses])
        units = sum([1 + (width >= self.range1) + (width >= self.range2) for width, samplenum in pulses])
        spdif_bitrate = int(self.samplerate * units / (2 * length))
        es = [samplenum - width - 1 for width, samplenum in pulses if width >= self.range2][0]
        self.putx(self.first_sample, es, [0, ['Signal Bitrate: %.3f Mbit/s (=> %.3f kHz)' % \
                  (spdif_bitrate / 1e6, (spdif_bitrate / (2 * 32)) / 1e3)]])

        # Decode the pulses that were seen until now.
        self.state = 'DECODE STREAM'
        for width, samplenum in pulses:
            self.pulse_width, self.samplenum = width, samplenum
            if self.state == 'DECODE STREAM':
                self.decode_stream()
            else:
                self.decode_preamble()

    def decode_stream(self):
        pulse = self.get_pulse_type()
        
        if pulse == 2:
            # Only a preamble has pulses of this length. If one comes within a
            # subframe, a part of the signal is missing. Drop the subframe.
            self.seen_preamble = False

        if not self.seen_preamble:
            # This is probably the start of a preamble, decode it.
            if pulse == 2:
                self.preamble.append(self.get_pulse_type())
                self.preamble_state == 0
                self.state = 'DECODE PREAMBLE'
                self.ss_edge = self.samplenum - self.pulse_width - 1
            return

        # We've seen a preamble.
        if pulse == 1 and self.first_one:
            self.first_one = False
            self.subframe.append([pulse, self.samplenum - \
                self.pulse_width - 1, self.samplenum])
        elif pulse == 1 and not self.first_one:
            self.subframe[-1][2] = self.samplenum
            self.putx(self.subframe[-1][1], self.samplenum, [2, ['1']])
            self.bitcount += 1
            self.first_one = True
        else:
            self.subframe.append([pulse, self.samplenum - \
                self.pulse_width - 1, self.samplenum])
            self.putx(self.samplenum - self.pulse_width - 1,
                      self.samplenum, [2, ['0']])
            self.bitcount += 1

        if self.bitcount == 28:
            # The LSB is sent first: 4 aux bits, then the 20 bits of the sample.
            aux_audio_data = self.subframe[0:4]
            sam_rot = ''
            for a in aux_audio_data:
                sam_rot = str(a[0]) + sam_rot
            sample = self.subframe[4:24]
            for s in sample:
                sam_rot = str(s[0]) + sam_rot
            validity = self.subframe[24:25]
            subcode_data = self.subframe[25:26]
            channel_status = self.subframe[26:27]
            parity = self.subframe[27:28]

            self.putx(aux_audio_data[0][1], aux_audio_data[3][2], \
                      [3, ['Aux 0x%x' % int(sam_rot[20:], 2), '0x%x' % int(sam_rot[20:], 2)]])
            self.putx(sample[0][1], sample[19][2], \
                      [3, ['Sample 0x%x' % int(sam_rot[:20], 2), '0x%x' % int(sam_rot[:20], 2)]])
            self.putx(aux_audio_data[0][1], sample[19][2], \
                      [4, ['Audio 0x%x' % int(sam_rot, 2), '0x%x' % int(sam_rot, 2)]])
            if validity[0][0] == 0:
                self.putx(validity[0][1], validity[0][2], [5, ['V']])
            else:
                self.putx(validity[0][1], validity[0][2], [5, ['E']])
            self.putx(subcode_data[0][1], subcode_data[0][2],
                [6, ['S: %d' % subcode_data[0][0]]])
            self.putx(channel_status[0][1], channel_status[0][2],
                [7, ['C: %d' % channel_status[0][0]]])
            self.putx(parity[0][1], parity[0][2], [8, ['P: %d' % parity[0][0]]])

            self.subframe = []
            self.seen_preamble = False
            self.bitcount = 0

    #Unknown Preamble
    def decode_preamble(self):
        if self.preamble_state == 0:
            self.preamble.append(self.get_pulse_type())
            self.preamble_state = 1
        elif self.preamble_state == 1:
            self.preamble.append(self.get_pulse_type())
            self.preamble_state = 2
        elif self.preamble_state == 2:
            self.preamble.append(self.get_pulse_type())
            self.preamble_state = 0
            self.state = 'DECODE STREAM'
            if self.preamble == [2, 0, 1, 0]:
                self.puty([1, ['Preamble W', 'W']])
                self.seen_preamble = True
            elif self.preamble == [2, 2, 1, 1]:
                self.puty([1, ['Preamble M', 'M']])
                self.seen_preamble = True
            elif self.preamble == [2, 1, 1, 2]:
                self.puty([1, ['Preamble B', 'B']])
                self.seen_preamble = True
            else:
                self.puty([1, ['Unknown Preamble', 'Unknown Prea.', 'U']])
            self.preamble = []
            self.subframe = []
            self.bitcount = 0
            self.first_one = True

        self.last_preamble = self.samplenum

    def decode(self):
        if not self.samplerate:
            raise SamplerateError('Cannot decode without samplerate.')

        # The first sample is not 0 if only a region is decoded.
        self.wait()
        self.first_sample = self.samplenum

        # Throw away first detected edge as it might be mangled data.
        self.wait({0: 'e'})
        self.samplenum_prev_edge = self.samplenum

        while True:
            # Wait for any edge (rising or falling).
            (data,) = self.wait({0: 'e'})
            self.pulse_width = self.samplenum - self.samplenum_prev_edge - 1
            self.samplenum_prev_edge = self.samplenum

            if self.state == 'GET FIRST PULSE WIDTH':
                self.find_first_pulse_width()
            elif self.state == 'GET SECOND PULSE WIDTH':
                self.find_second_pulse_width()
            elif self.state == 'GET THIRD PULSE WIDTH':
                self.find_third_pulse_width()
            elif self.state == 'DECODE STREAM':
                self.decode_stream()
            elif self.state == 'DECODE PREAMBLE':
                self.decode_preamble()
