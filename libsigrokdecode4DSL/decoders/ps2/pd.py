##
## This file is part of the libsigrokdecode project.
##
## Copyright (C) 2016 Daniel Schulte <trilader@schroedingers-bit.net>
## Copyright (C) 2019 DreamSourceLab <support@dreamsourcelab.com>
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

import sigrokdecode as srd
from collections import namedtuple

class Ann:
    BIT, HSTART, DSTART, STOP, PARITY_OK, PARITY_ERR, DATA, WORD, ACK = range(9)

Bit = namedtuple('Bit', 'val ss es')

class FrameBroken(Exception):
    pass

class Decoder(srd.Decoder):
    api_version = 3
    id = 'ps2'
    name = 'PS/2'
    longname = 'PS/2'
    desc = 'PS/2 keyboard/mouse interface.'
    license = 'gplv2+'
    inputs = ['logic']
    outputs = []
    tags = ['PC']
    channels = (
        {'id': 'clk', 'type': 0, 'name': 'Clock', 'desc': 'Clock line', 'idn':'dec_ps2_chan_clk'},
        {'id': 'data', 'type': 107, 'name': 'Data', 'desc': 'Data line', 'idn':'dec_ps2_chan_data'},
    )
    options = (
        {'id': 'HtoD_Clock', 'desc': 'HtoD_Clock',
            'default': 'rise', 'values': ('rise', 'fall'), 'idn':'dec_ps2_opt_HtoD_Clock'},
        {'id': 'DtoH_Clock', 'desc': 'DtoH_Clock',
            'default': 'fall', 'values': ('fall', 'rise'), 'idn':'dec_ps2_opt_DtoH_Clock'},
    )
    annotations = (
        ('207', 'bit', 'Bit'),
        ('109', 'HSTART', 'HSTART'),
        ('50', 'DSTART', 'DSTART'),
        ('1000', 'stop-bit', 'Stop bit'),
        ('7', 'parity-ok', 'Parity OK bit'),
        ('1000', 'parity-err', 'Parity error bit'),
        ('40', 'data-bit', 'Data bit'),
        ('65', 'word', 'Word'),
        ('75', 'ACK', 'ACK'),
    )
    annotation_rows = (
        ('bits', 'Bits', (0,)),
        ('fields', 'Fields', (1, 2, 3, 4, 5, 6, 7, 8)),
    )

    def __init__(self):
        self.reset()

    def reset(self):
        self.bits = []
        self.samplenum = 0
        self.bitcount = 0
        self.state = 'NULL'
        self.ss = self.es = 0
        self.HtoDss = 0
        self.max_phase = 0

    def metadata(self, key, value):
        if key == srd.SRD_CONF_SAMPLERATE:
            # Within a frame the clock is high or low for 30 to 50 us. If it
            # doesn't change for 100 us, the rest of the frame won't come.
            self.max_phase = int(value * 100e-6)

    def start(self):
        self.out_ann = self.register(srd.OUTPUT_ANN)
        self.HtoD = 1 if self.options['HtoD_Clock'] == 'rise' else 0
        self.DtoH = 1 if self.options['DtoH_Clock'] == 'fall' else 0
    def putb(self, bit, ann_idx):
        b = self.bits[bit]
        self.put(b.ss, b.es, self.out_ann, [ann_idx, [str(b.val)]])

    def putx(self, bit, ann):
        self.put(self.bits[bit].ss, self.bits[bit].es, self.out_ann, ann)

    def wait_clock(self, edge):
        # Wait for a rising ('r') or falling ('f') clock edge within a frame.
        conds = [{0: 'e'}]
        if self.max_phase > 0:
            conds.append({'skip': self.max_phase})
        while True:
            (clock_pin, data_pin) = self.wait(conds)
            if not (self.matched & (0b1 << 0)):
                # The host broke off the frame, or the capture started within it.
                # If the clock is low, the host holds it and may want to send.
                self.bits, self.bitcount = [], 0
                self.HtoDss = 1 - clock_pin
                raise FrameBroken
            if clock_pin == (1 if edge == 'r' else 0):
                return (clock_pin, data_pin)

    def wait_host_start(self):
        # The host holds the clock low. If data is low when it lets the clock go,
        # that is the start bit of a command. If data is high, the host only
        # stopped the device for a moment.
        self.HtoDss = 0
        (clock_pin, data_pin) = self.wait({0: 'r'})
        if data_pin == 0:
            self.state = 'HtoD'
            self.handle_bits(data_pin)
            self.wait({0: 'f'})

    def handle_bits(self, datapin, es=None):
        # Ignore non start condition bits (useful during keyboard init).
        if self.bitcount == 0 and datapin == 1:
            self.state = 'HtoD'
            (clock_pin, datapin) = self.wait({0: 'r'})
        

        # Store individual bits and their start/end samplenumbers.
        self.bits.append(Bit(datapin, self.samplenum, self.samplenum))

        # Fix up end sample numbers of the bits.
        if self.bitcount > 0:
            b = self.bits[self.bitcount - 1]
            self.bits[self.bitcount - 1] = Bit(b.val, b.ss, self.samplenum if es is None else es)
        if self.bitcount == 11:
            self.bitwidth = self.bits[1].es - self.bits[2].es
            b = self.bits[-1]
            self.bits[-1] = Bit(b.val, b.ss, b.es + self.bitwidth)

        # Find all 11 bits. Start + 8 data + odd parity + stop.
        if self.bitcount < 11:
            self.bitcount += 1
            return

        # Extract data word.
        word = 0
        for i in range(8):
            word |= (self.bits[i + 1].val << i)

        # Calculate parity.
        parity_ok = (bin(word).count('1') + self.bits[9].val) % 2 == 1

        # Emit annotations.
        for i in range(11):
            self.putb(i, Ann.BIT)
        if self.state == 'HtoD':
            self.putx(0, [Ann.HSTART, ['Host Start', 'HStart', 'HS']])
        if self.state == 'DtoH':
            self.putx(0, [Ann.DSTART, ['Device Start', 'Device', 'DS']])
        self.put(self.bits[1].ss, self.bits[8].es, self.out_ann, [Ann.WORD,
                 ['Data: %02x' % word, 'D: %02x' % word, '%02x' % word]])
        if parity_ok:
            self.putx(9, [Ann.PARITY_OK, ['Parity OK', 'Par OK', 'P']])
        else:
            self.putx(9, [Ann.PARITY_ERR, ['Parity error', 'Par err', 'PE']])
        self.putx(10, [Ann.STOP, ['Stop bit', 'Stop', 'St', 'T']])

        self.bits, self.bitcount = [], 0
        self.state == 'NULL'

    def decode(self):
        while True:
            try:
                self.decode_frames()
            except FrameBroken:
                pass

    def decode_frames(self):
        while True:
            # Sample data bits on falling clock edge.
            if self.bitcount == 0:
                if self.HtoDss :
                    self.wait_host_start()
                else:
                    (clock_pin, data_pin) = self.wait([{0: 'f',1: 'r'},{0: 'f',1: 'f'},{0: 'f',1: 'h'},{0: 'f',1: 'l'}])
                    if (self.matched & (0b1 << 0)):
                        continue
                    if (self.matched & (0b1 << 2)):
                        self.wait_host_start()
                    elif (self.matched & (0b1 << 3)):
                        # Data went low shortly before the clock, at low sampling rates in the same
                        # sample: the device starts. A host that pulls both lines low at once is
                        # recognized by holding the clock for more than 100 us.
                        self.state = 'DtoH'
                        self.handle_bits(data_pin)
                if self.bitcount == 0:
                    continue
            if self.state == 'HtoD':
                if self.HtoD :
                    (clock_pin, data_pin) = self.wait_clock('r')
                else:
                    (clock_pin, data_pin) = self.wait_clock('f')
                self.handle_bits(data_pin)
                if (self.bitcount == 10):
                    (clock_pin, data_pin) = self.wait_clock('r')
                    self.handle_bits(data_pin)
                if (self.bitcount == 11):
                    (clock_pin, data_pin) = self.wait({0: 'f'})
                    self.handle_bits(data_pin)
                    self.ss = self.samplenum
                    (clock_pin, data_pin) = self.wait({0: 'r'})
                    self.es = self.samplenum
                    self.put(self.ss,self.es,self.out_ann,[Ann.ACK, ['ACK', 'ACK', 'ACK', 'A']])
                    self.HtoDss = 0
            if self.state == 'DtoH':
                if self.DtoH :
                    (clock_pin, data_pin) = self.wait_clock('f')
                else:
                    if (self.bitcount == 1):
                        self.wait_clock('r') # Still the start bit.
                    (clock_pin, data_pin) = self.wait_clock('r')
                self.handle_bits(data_pin)
                if (self.bitcount == 11 and not self.DtoH):
                    # This was the last rising edge of the frame. The stop bit
                    # ends after half a clock period.
                    b = self.bits[9]
                    self.handle_bits(data_pin, self.samplenum + (b.es - b.ss) // 2)
                elif (self.bitcount == 11):
                    (clock_pin, data_pin) = self.wait([{1: 'f'},{0: 'r'}])
                    if (self.matched & (0b1 << 0)):
                        self.handle_bits(data_pin)
                        self.HtoDss = 1
                    if (self.matched & (0b1 << 1)):
                        self.handle_bits(data_pin)
                        self.HtoDss = 0