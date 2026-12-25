##
## This file is part of the libsigrokdecode project.
##
## Copyright (C) 2012 Uwe Hermann <uwe@hermann-uwe.de>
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

class Decoder(srd.Decoder):
    api_version = 3
    id = 'mlx90614'
    name = 'MLX90614'
    longname = 'Melexis MLX90614'
    desc = 'Melexis MLX90614 infrared thermometer protocol.'
    license = 'gplv2+'
    inputs = ['i2c']
    outputs = []
    tags = ['IC', 'Sensor']
    annotations = (
        ('celsius', 'Temperature / °C'),
        ('kelvin', 'Temperature / K'),
    )
    annotation_rows = (
        ('temps-celsius', 'Temperature / °C', (0,)),
        ('temps-kelvin', 'Temperature / K', (1,)),
    )

    def __init__(self):
        self.reset()

    def reset(self):
        self.state = 'IDLE'
        self.data = []

    def start(self):
        self.out_ann = self.register(srd.OUTPUT_ANN)

    def putx(self, data):
        self.put(self.ss, self.es, self.out_ann, data)

    # Quick hack implementation! This needs to be improved a lot!
    def decode(self, ss, es, data):
        cmd, databyte = data

        # State machine. The master writes the number of a register and, after a
        # repeated start, reads its low byte, its high byte and a checksum.
        if cmd == 'START' or (cmd == 'START REPEAT' and self.state != 'GET START REPEAT'):
            self.state = 'GET ADDRESS WRITE'
        elif self.state == 'GET ADDRESS WRITE':
            if cmd != 'ADDRESS WRITE' or databyte != 0x5A:
                return
            self.state = 'GET REGISTER'
        elif self.state == 'GET REGISTER':
            if cmd != 'DATA WRITE':
                return
            # Ambient temperature and the temperatures of object 1 and 2.
            self.state = 'GET START REPEAT' if databyte in (0x06, 0x07, 0x08) else 'IDLE'
        elif self.state == 'GET START REPEAT':
            if cmd != 'START REPEAT':
                return
            self.state = 'GET ADDRESS READ'
        elif self.state == 'GET ADDRESS READ':
            if cmd != 'ADDRESS READ' or databyte != 0x5A:
                return
            self.data = []
            self.state = 'GET TEMPERATURE'
        elif self.state == 'GET TEMPERATURE':
            if cmd != 'DATA READ':
                return
            self.data.append(databyte)
            if len(self.data) == 1:
                self.ss = ss
            else:
                self.es = es
                kelvin = (self.data[0] | (self.data[1] << 8)) * 0.02
                celsius = kelvin - 273.15
                self.putx([0, ['Temperature: %3.2f °C' % celsius]])
                self.putx([1, ['Temperature: %3.2f K' % kelvin]])
                self.state = 'IDLE'
