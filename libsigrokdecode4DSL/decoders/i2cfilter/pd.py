##
## This file is part of the libsigrokdecode project.
##
## Copyright (C) 2012 Bert Vermeulen <bert@biot.com>
## Copyright (C) 2012 Uwe Hermann <uwe@hermann-uwe.de>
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

# TODO: Support for filtering out multiple slave/direction pairs?

import sigrokdecode as srd

class Decoder(srd.Decoder):
    api_version = 3
    id = 'i2cfilter'
    name = 'I²C filter'
    longname = 'I²C filter'
    desc = 'Filter out addresses/directions in an I²C stream.'
    license = 'gplv3+'
    inputs = ['i2c']
    outputs = ['i2c']
    tags = ['Util']
    options = (
        {'id': 'address', 'desc': 'Address to filter out of the I²C stream',
            'default': 0, 'idn':'dec_i2cfilter_opt_address'},
        {'id': 'direction', 'desc': 'Direction to filter', 'default': 'both',
            'values': ('read', 'write', 'both'), 'idn':'dec_i2cfilter_opt_direction'}
    )

    def __init__(self):
        self.reset()

    def reset(self):
        self.curslave = -1
        self.curdirection = None
        self.packets = [] # Local cache of I²C packets
        self.stop_pending = False # Whether the output lacks a STOP so far

    def start(self):
        self.out_python = self.register(srd.OUTPUT_PYTHON, proto_id='i2c')
        if self.options['address'] not in range(0, 127 + 1):
            raise Exception('Invalid slave (must be 0..127).')

    # Output the chunk of I²C packets in the cache, or drop it.
    def handle_chunk(self):
        chunk, self.packets = self.packets, []

        # If this chunk was not for the correct slave, drop it.
        keep = self.options['address'] in (0, self.curslave)

        # If this chunk was not in the right direction, drop it.
        if self.options['direction'] not in ('both', self.curdirection):
            keep = False

        # Decoders on top need whole transfers. If only one of the two chunks
        # around a repeated START remains, it becomes the START of the second
        # one or the STOP of the first one.
        if chunk and chunk[0][2][0] == 'START REPEAT' and keep != self.stop_pending:
            ss, es, _ = chunk[0]
            if keep:
                chunk[0] = [ss, es, ['START', None]]
            else:
                self.put(ss, es, self.out_python, ['STOP', None])
                self.stop_pending = False

        # Otherwise, send out the whole chunk of I²C packets.
        if keep:
            for p in chunk:
                self.put(p[0], p[1], self.out_python, p[2])
                self.stop_pending = p[2][0] != 'STOP'

    # Grab I²C packets into a local cache, until an I²C STOP condition
    # packet comes along, or a repeated START, with which the next chunk
    # begins. At some point before that, there will have been an ADDRESS
    # READ or ADDRESS WRITE which contains the I²C address of the slave
    # that the master wants to talk to.
    # If that slave shall be filtered, output the cache (all packets from
    # START to STOP) as proto 'i2c', otherwise drop it.
    def decode(self, ss, es, data):

        cmd, databyte = data

        if cmd == 'START REPEAT':
            self.handle_chunk()

        # Add the I²C packet to our local cache.
        self.packets.append([ss, es, data])

        if cmd in ('ADDRESS READ', 'ADDRESS WRITE'):
            self.curslave = databyte
            self.curdirection = cmd[8:].lower()
        elif cmd == 'STOP':
            self.handle_chunk()
