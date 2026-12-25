##
## This file is part of the libsigrokdecode project.
##
## Copyright (C) 2020 Analog Devices Inc.
##
## This program is free software; you can redistribute it and/or modify
## it under the terms of the GNU General Public License as published by
## the Free Software Foundation; either version 3 of the License, or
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

input_voltage_format = ['%.6fV', '%.2fV']

class ChannelError(Exception):
    pass

class Decoder(srd.Decoder):
    api_version = 3
    id = 'ltc242x'
    name = 'LTC242x'
    longname = 'Linear Technology LTC242x'
    desc = 'Linear Technology LTC2421/LTC2422 1-/2-channel 20-bit ADC.'
    license = 'gplv2+'
    inputs = ['spi']
    outputs = []
    tags = ['IC', 'Analog/digital']
    annotations = (
        ('ch0_voltage', 'CH0 voltage'),
        ('ch1_voltage', 'CH1 voltage'),
    )
    annotation_rows = (
        ('ch0_voltages', 'CH0 voltages', (0,)),
        ('ch1_voltages', 'CH1 voltages', (1,)),
    )
    options = (
        {'id': 'vref', 'desc': 'Reference voltage (V)', 'default': 1.5, 'idn':'dec_ltc242x_opt_vref'},
    )

    def __init__(self):
        self.reset()

    def reset(self):
        self.data = 0
        self.bitcount = 0
        self.ss, self.es = 0, 0

    def start(self):
        self.out_ann = self.register(srd.OUTPUT_ANN)

    def handle_input_voltage(self, data):
        input_voltage = data & 0x3FFFFF
        input_voltage = -(2**21 - input_voltage)
        input_voltage = (input_voltage / 0x100000) * self.options['vref']
        ann = []
        for format in input_voltage_format:
            ann.append(format % input_voltage)

        channel = (data & (1 << 22)) >> 22
        self.put(self.ss, self.es, self.out_ann, [channel, ann])

    def decode(self, ss, es, data):
        ptype = data[0]

        if ptype == 'CS-CHANGE':
            cs_old, cs_new = data[1:]
            if cs_old is not None and cs_old == 0 and cs_new == 1:
                self.es = es
                self.data >>= 1
                # A result has 24 bits and begins with a 0. With fewer the host
                # only polled for the end of the conversion, or gave up the
                # transfer. While a conversion runs, before or after the result,
                # the chip sends ones.
                while self.bitcount >= 24:
                    if not self.data & (1 << (self.bitcount - 1)):
                        self.handle_input_voltage(self.data >> (self.bitcount - 24))
                        break
                    self.bitcount -= 1

                self.data = 0
                self.bitcount = 0
            elif cs_new == 0:
                self.ss = ss

        elif ptype == 'BITS':
            miso = data[2]
            if miso is None:
                raise ChannelError('MISO pin required.')
            self.bitcount += len(miso)
            for bit in reversed(miso):
                self.data = self.data | bit[0]

                self.data <<= 1
