##
## This file is part of the libsigrokdecode project.
##
## Copyright (C) 2015 Google, Inc
## Copyright (C) 2018 davidanger <davidanger@163.com>
## Copyright (C) 2018 Peter Hazenberg <sigrok@haas-en-berg.nl>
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
# 2023-8-28 Extended Message and EPR Message Update
#

import sigrokdecode as srd
import zlib   # for crc32

# BMC encoding with a 600kHz datarate
UI_US = 1000000/600000.0

# Threshold to discriminate half-1 from 0 in Binary Mark Conding
THRESHOLD_US = (UI_US + 2 * UI_US) / 2

# Control Message type
CTRL_TYPES = {
    0: 'reserved',
    1: 'GOOD CRC',
    2: 'GOTO MIN',
    3: 'ACCEPT',
    4: 'REJECT',
    5: 'PING',
    6: 'PS RDY',
    7: 'GET SOURCE CAP',
    8: 'GET SINK CAP',
    9: 'DR SWAP',
    10: 'PR SWAP',
    11: 'VCONN SWAP',
    12: 'WAIT',
    13: 'SOFT RESET',
    14: 'reserved',
    15: 'reserved',
    16: 'Not Supported',
    17: 'Get_Source_Cap_Extended',
    18: 'Get_Status',
    19: 'FR_Swap',
    20: 'Get_PPS_Status',
    21: 'Get_Country_Codes',
    22: 'Get_Sink_Cap_Extended',
    23: 'Get_Source_Info',
    24: 'Get_Revision',
}

# Data message type
DATA_TYPES = {
    1: 'SOURCE CAP',
    2: 'REQUEST',
    3: 'BIST',
    4: 'SINK CAP',
    5: 'Battery_Status',
    6: 'Alert',
    7: 'Get_Country_Info',
    8: 'Enter_USB',
    9: 'EPR_Request',
    10: 'EPR_Mode',
    11: 'Source_Info',
    12: 'Revision',
    15: 'VDM'
}

# Extended message type
EXTENDED_TYPES = {
    1: 'Source_Cap_Extended',
    2: 'Status',
    3: 'Get_Battery_Cap',
    4: 'Get_Battery_Status',
    5: 'Battery_Cap',
    6: 'Get_Manufacturer_Info',
    7: 'Manufacturer_Info',
    8: 'Security_Request',
    9: 'Security_Response',
    10: 'Firmware_Update_Request',
    11: 'Firmware_Update_Response',
    12: 'PPS_Status',
    13: 'Country_Info',
    14: 'Country_Codes',
    15: 'Sink_Capabilities_Extended',
    16: 'Extended_Control',
    17: 'EPR_Source_Capabilities',
    18: 'EPR_Sink_Capabilities',
    30: 'Vendor_Defined_Extended'
}


# 4b5b encoding of the symbols
DEC4B5B = [
    0x10,   # Error      00000
    0x10,   # Error      00001
    0x10,   # Error      00010
    0x10,   # Error      00011
    0x10,   # Error      00100
    0x10,   # Error      00101
    0x13,   # Sync-3     00110
    0x14,   # RST-1      00111
    0x10,   # Error      01000
    0x01,   # 1 = 0001   01001
    0x04,   # 4 = 0100   01010
    0x05,   # 5 = 0101   01011
    0x10,   # Error      01100
    0x16,   # EOP        01101
    0x06,   # 6 = 0110   01110
    0x07,   # 7 = 0111   01111
    0x10,   # Error      10000
    0x12,   # Sync-2     10001
    0x08,   # 8 = 1000   10010
    0x09,   # 9 = 1001   10011
    0x02,   # 2 = 0010   10100
    0x03,   # 3 = 0011   10101
    0x0A,   # A = 1010   10110
    0x0B,   # B = 1011   10111
    0x11,   # Sync-1     11000
    0x15,   # RST-2      11001
    0x0C,   # C = 1100   11010
    0x0D,   # D = 1101   11011
    0x0E,   # E = 1110   11100
    0x0F,   # F = 1111   11101
    0x00,   # 0 = 0000   11110
    0x10,   # Error      11111
]
SYM_ERR = 0x10
SYNC1 = 0x11
SYNC2 = 0x12
SYNC3 = 0x13
RST1 = 0x14
RST2 = 0x15
EOP = 0x16
SYNC_CODES = [SYNC1, SYNC2, SYNC3]
HRST_CODES = [RST1, RST1, RST1, RST2]

SOP_SEQUENCES = [
    (SYNC1, SYNC1, SYNC1, SYNC2),
    (SYNC1, SYNC1, SYNC3, SYNC3),
    (SYNC1, SYNC3, SYNC1, SYNC3),
    (SYNC1, RST2,  RST2,  SYNC3),
    (SYNC1, RST2,  SYNC3, SYNC2),
    (RST1,  SYNC1, RST1,  SYNC3),
    (RST1,  RST1,  RST1,   RST2),
]
START_OF_PACKETS = {
    SOP_SEQUENCES[0]: 'SOP',
    SOP_SEQUENCES[1]: "SOP'",
    SOP_SEQUENCES[2]: 'SOP"',
    SOP_SEQUENCES[3]: "SOP' Debug",
    SOP_SEQUENCES[4]: 'SOP" Debug',
    SOP_SEQUENCES[5]: 'Cable Reset',
    SOP_SEQUENCES[6]: 'Hard Reset',
}

SYM_NAME = [
    ['0x0', '0'],
    ['0x1', '1'],
    ['0x2', '2'],
    ['0x3', '3'],
    ['0x4', '4'],
    ['0x5', '5'],
    ['0x6', '6'],
    ['0x7', '7'],
    ['0x8', '8'],
    ['0x9', '9'],
    ['0xA', 'A'],
    ['0xB', 'B'],
    ['0xC', 'C'],
    ['0xD', 'D'],
    ['0xE', 'E'],
    ['0xF', 'F'],
    ['ERROR', 'X'],
    ['SYNC-1', 'S1'],
    ['SYNC-2', 'S2'],
    ['SYNC-3', 'S3'],
    ['RST-1', 'R1'],
    ['RST-2', 'R2'],
    ['EOP', '#'],
]

RDO_FLAGS = {
    (1 << 23): 'unchunked',
    (1 << 24): 'no_suspend',
    (1 << 25): 'comm_cap',
    (1 << 26): 'cap_mismatch',
    (1 << 27): 'give_back'
}

BIST_MODES = {
        0: 'Receiver',
        1: 'Transmit',
        2: 'Counters',
        3: 'Carrier 0',
        4: 'Carrier 1',
        5: 'Carrier 2',
        6: 'Carrier 3',
        7: 'Eye',
        8: 'Test Data',
        9: 'Shared Test Mode Entry',
        10: 'Shared Test Mode Exit',
}

VDM_CMDS = {
        1: 'Disc Ident',
        2: 'Disc SVID',
        3: 'Disc Mode',
        4: 'Enter Mode',
        5: 'Exit Mode',
        6: 'Attention',
        # 16..31: SVID Specific Commands
        # DisplayPort Commands
        16: 'DP Status',
        17: 'DP Configure',
}
VDM_ACK = ['REQ', 'ACK', 'NAK', 'BSY']

EPR_MODE_ACTION = {
        1: 'Enter',
        2: 'Enter Acknowledged',
        3: 'Enter Succeeded',
        4: 'Enter Failed',
        5: 'Exit'
}
EPR_MODE_DATA = {
        0: 'Unknown cause',
        1: 'Cable not EPR capable',
        2: 'Source failed to become Vconn source',
        3: 'EPR Mode Capable bit not set in RDO',
        4: 'Source unable to enter EPR Mode at this time',
        5: 'EPR Mode Capable bit not set in PDO'
}
EXT_CONTROL_MSG_TYPES = {
        1: 'EPR Get Source_Cap',
        2: 'EPR Get Sink Cap',
        3: 'EPR KeepAlive',
        4: 'EPR KeepAlive Ack'
}

# Extended messages that start with a vendor ID and a product ID
EXT_VID_PID_TYPES = (1, 5, 7, 15)

# Values of cap_mark for the kinds of PDOs, which tell how to read a request
FIXED, BATTERY, VARIABLE, PPS, AVS = range(5)

class SamplerateError(Exception):
    pass

class TruncatedError(Exception):
    pass

class Decoder(srd.Decoder):
    api_version = 3
    id = 'usb_power_delivery'
    name = 'USB PD'
    longname = 'USB Power Delivery'
    desc = 'USB Power Delivery protocol.'
    license = 'gplv2+'
    inputs = ['logic']
    outputs = ['usb_pd']
    tags = ['PC']
    channels = (
        {'id': 'cc1', 'name': 'CC1', 'desc': 'Configuration Channel 1', 'idn':'dec_usb_power_delivery_chan_cc1'},
    )
    optional_channels = (
        {'id': 'cc2', 'name': 'CC2', 'desc': 'Configuration Channel 2', 'idn':'dec_usb_power_delivery_opt_chan_cc2'},
    )
    options = (
        {'id': 'fulltext', 'desc': 'Full text decoding of packets',
         'default': 'no', 'values': ('yes', 'no'), 'idn':'dec_usb_power_delivery_opt_fulltext'},
    )
    annotations = (
        ('type', 'Packet Type'),
        ('preamble', 'Preamble'),
        ('sop', 'Start of Packet'),
        ('header', 'Header'),
        ('data', 'Data'),
        ('crc', 'Checksum'),
        ('eop', 'End Of Packet'),
        ('sym', '4b5b symbols'),
        ('warnings', 'Warnings'),
        ('src', 'Source Message'),
        ('snk', 'Sink Message'),
        ('payload', 'Payload'),
        ('text', 'Plain text'),
    )
    annotation_rows = (
       ('4b5b', 'Symbols', (7,)),
       ('phase', 'Parts', (1, 2, 3, 4, 5, 6)),
       ('payload', 'Payload', (11,)),
       ('type', 'Type', (0, 9, 10)),
       ('warnings', 'Warnings', (8,)),
       ('text', 'Full text', (12,)),
    )
    binary = (
        ('raw-data', 'RAW binary data'),
    )

    stored_pdos = {}

    def get_request(self, rdo):
        pos = (rdo >> 28) & 0x0F

        op_ma = ((rdo >> 10) & 0x3ff) * 0.01
        max_ma = (rdo & 0x3ff) * 0.01

        mark = self.cap_mark[pos]
        if mark in (PPS, AVS):
            op_v = ((rdo >> 9) & 0x7ff) * (0.025 if mark == AVS else 0.02)
            op_a = (rdo & 0xff) * 0.05
            t_settings = '%gV %gA' % (op_v, op_a)
        elif mark == BATTERY:
            op_w = ((rdo >> 10) & 0x3ff) * 0.25
            mp_w = (rdo & 0x3ff) * 0.25
            t_settings = '%gW (operating)' % op_w
        else:
            op_a = ((rdo >> 10) & 0x3ff) * 0.01
            max_a = (rdo & 0x3ff) * 0.01
            t_settings = '%gA (operating) / %gA (max)' % (op_a, max_a)

        t_flags = ''
        for f in sorted(RDO_FLAGS.keys(), reverse = True):
            if rdo & f:
                t_flags += ' [' + RDO_FLAGS[f] + ']'

        if pos in self.stored_pdos.keys():
            t_pdo = '#%d: %s' % (pos, self.stored_pdos[pos])
        else:
            t_pdo = '#%d' % (pos)

        return '(PDO %s) %s%s' % (t_pdo, t_settings, t_flags)

    def get_source_sink_cap(self, pdo, idx, source):
        t1 = (pdo >> 30) & 3
        mark = t1

        flags = {}
        if t1 == 0:
            t_name = 'Fixed'
            if source:
                flags = {
                    (1 << 29): 'dual_role_power',
                    (1 << 28): 'suspend',
                    (1 << 27): 'unconstrained',
                    (1 << 26): 'comm_cap',
                    (1 << 25): 'dual_role_data',
                    (1 << 24): 'unchunked',
                }
            else: # Sink
                flags = {
                    (1 << 29): 'dual_role_power',
                    (1 << 28): 'high_capability',
                    (1 << 27): 'unconstrained',
                    (1 << 26): 'comm_cap',
                    (1 << 25): 'dual_role_data',
                }
                # Not flags, but the values of a field of two bits
                fr_swap = {
                    (0b01 << 23): 'fr_swap default power',
                    (0b10 << 23): 'fr_swap 1.5 A',
                    (0b11 << 23): 'fr_swap 3.0 A',
                }
                current = pdo & (0b11 << 23)
                if current:
                    flags[current] = fr_swap[current]
            mv = ((pdo >> 10) & 0x3ff) * 0.05
            ma = ((pdo >>  0) & 0x3ff) * 0.01
            p = '%gV %gA (%gW)' % (mv, ma, mv*ma)
            stored = '%s %gV' % (t_name, mv)
        elif t1 == 1:
            t_name = 'Battery'
            flags = {} # No flags defined for Battery PDO in PD 3.0 spec
            minv = ((pdo >> 10) & 0x3ff) * 0.05
            maxv = ((pdo >> 20) & 0x3ff) * 0.05
            mw   = ((pdo >>  0) & 0x3ff) * 0.25
            p = '%g/%gV %gW' % (minv, maxv, mw)
            stored = '%s %g/%gV' % (t_name, minv, maxv)
        elif t1 == 2:
            t_name = 'Variable'
            flags = {} # No flags defined for Variable PDO in PD 3.0 spec
            minv = ((pdo >> 10) & 0x3ff) * 0.05
            maxv = ((pdo >> 20) & 0x3ff) * 0.05
            ma   = ((pdo >>  0) & 0x3ff) * 0.01
            p = '%g/%gV %gA (%gW)' % (minv, maxv, ma, maxv*ma)
            stored = '%s %g/%gV' % (t_name, minv, maxv)
        elif t1 == 3:
            t2 = (pdo >> 28) & 3
            if t2 == 0:
                t_name = 'PPS'
                flags = {
                    (1 << 29): 'power_limited',
                }
                minv = ((pdo >> 8) & 0xff) * 0.1
                maxv = ((pdo >> 17) & 0xff) * 0.1
                ma = ((pdo >> 0) & 0xff) * 0.05
                p = '%g/%gV %gA (%gW)' % (minv, maxv, ma, maxv*ma)
                if (pdo >> 27) & 0x1:
                    p += ' [limited]'
                stored = '%s %g/%gV' % (t_name, minv, maxv)
            elif t2 == 1:
                t_name = 'EPR AVS'
                mark = AVS
                minv = ((pdo >> 8) & 0xff) * 0.1
                maxv = ((pdo >> 17) & 0x1ff) * 0.1
                p = '%g/%gV %gW' % (minv, maxv, pdo & 0xff)
                stored = '%s %g/%gV' % (t_name, minv, maxv)
            elif t2 == 2:
                t_name = 'SPR AVS'
                mark = AVS
                # The second current is 0 if the supply ends at 15 V.
                ma1 = ((pdo >> 10) & 0x3ff) * 0.01
                ma2 = ((pdo >>  0) & 0x3ff) * 0.01
                p = '9/15V %gA' % (ma1)
                if ma2:
                    p += ', 15/20V %gA' % (ma2)
                stored = '%s 9/%dV' % (t_name, 20 if ma2 else 15)
            else:
                t_name = 'Reserved APDO: '+bin(t2)
                p = '[raw: %s]' % (bin(pdo))
                stored = '%s %s' % (t_name, p)
        # Requests refer to the list of the source.
        if source:
            self.cap_mark[idx] = mark
            self.stored_pdos[idx] = stored
        t_flags = ''
        for f in sorted(flags.keys(), reverse = True):
            if pdo & f:
                t_flags += ' [' + flags[f] + ']'
        return '[%s] %s%s' % (t_name, p, t_flags)

    def get_vdm(self, idx, data):
        if idx == 0: # VDM header
            vid = data >> 16
            struct = data & (1 << 15)
            txt = 'VDM'
            if struct: # Structured VDM
                cmd = data & 0x1f
                src = data & (1 << 5)
                ack = (data >> 6) & 3
                pos = (data >> 8) & 7
                ver = (data >> 13) & 3
                txt = VDM_ACK[ack] + ' '
                txt += VDM_CMDS[cmd] if cmd in VDM_CMDS else 'cmd?'
                txt += ' pos %d' % (pos) if pos else ' '
            else: # Unstructured VDM
                txt = 'unstruct [%04x]' % (data & 0x7fff)
            txt += ' SVID:%04x' % (vid)
        else: # VDM payload
            txt = 'VDO:%08x' % (data)
        return txt

    def get_bist(self, idx, data):
        mode = data >> 28
        counter = data & 0xffff
        mode_name = BIST_MODES[mode] if mode in BIST_MODES else 'INVALID'
        if mode == 2:
            mode_name = 'Counter[= %d]' % (counter)
        # TODO: Check all 0 bits are 0 / emit warnings.
        return 'mode %s' % (mode_name) if idx == 0 else 'invalid BRO'

    def get_hex(self, data, count):
        # The bytes in the order in which they were sent, the low byte first
        return ' '.join(['%02x' % ((data >> (8 * i)) & 0xFF) for i in range(count)])

    def get_ext_payload(self, t, idx, data, count):
        first = idx == 0 and self.chunk_num == 0
        if t == 16 and first:
            return self.get_ext_control_type(idx, data)
        if t in (17, 18): # PDOs; chunks can end in the middle of one
            return '%0*x' % (2 * count, data)
        if t in EXT_VID_PID_TYPES and first and count == 4:
            return 'VID:%04x PID:%04x' % (data & 0xFFFF, (data >> 16) & 0xFFFF)
        return self.get_hex(data, count)

    def get_epr_mode(self, idx, data):
        action = data >> 24
        txt = EPR_MODE_ACTION.get(action, 'Unknown (0x%02x)' % (action))
        if action == 4:
            cause = (data >> 16) & 0xFF
            txt += '  '
            txt += EPR_MODE_DATA.get(cause, 'Unknown (0x%02x)' % (cause))
        return txt

    def get_ext_control_type(self, idx, data):
        t = data & 0xFF
        txt = EXT_CONTROL_MSG_TYPES.get(t, 'Unknown (0x%02x)' % (t))
        return txt

    def put_ext_head(self, s0, s1):
        txt = 'Chunked: {}  '.  format(self.chunked)
        txt += 'Chunk Num: {}  '.format(self.chunk_num)
        txt += 'Req Chunk: {}  '.format(self.req_chunk)
        txt += 'Data Size: {}  '.format(self.data_size)

        self.putx(s0, s1, [11, [txt, txt]])

    def putpayload(self, s0, s1, idx):
        t = self.head_type() if self.head_ext() == 0 else 255
			
        txt = '['+str(idx+1)+'] '
        # Extended Message
        if t == 255:
            t = self.head_type()
            # A byte has two symbols of 5 bits.
            txt += self.get_ext_payload(t, idx, self.ext_data[idx], (s1 - s0) // 10)

        # Others
        elif t == 2:
            txt += self.get_request(self.data[idx])
        elif t == 1 or t == 4:
            txt += self.get_source_sink_cap(self.data[idx], idx+1, t==1)
        elif t == 15:
            txt += self.get_vdm(idx, self.data[idx])
        elif t == 3:
            txt += self.get_bist(idx, self.data[idx])
        elif t == 10:
            txt += self.get_epr_mode(idx, self.data[idx])
        elif t == 9:
            # The second object is a copy of the PDO that the first one asks for.
            pos = (self.data[0] >> 28) & 0x0F
            if idx == 0:
                if len(self.data) > 1:
                    self.get_source_sink_cap(self.data[1], pos, True)
                txt += self.get_request(self.data[idx])
            else:
                txt += self.get_source_sink_cap(self.data[idx], pos, True)

        self.putx(s0, s1, [11, [txt, txt]])
        self.text += ' - ' + txt

    def puthead(self):
        ann_type = 9 if self.head_power_role() else 10
        role = 'SRC' if self.head_power_role() else 'SNK'
        if self.head_data_role() != self.head_power_role():
            role += '/DFP' if self.head_data_role() else '/UFP'
        if self.sop in ("SOP'", 'SOP"'):
            # Bit 8 tells here who of the cable plug and the port has sent the
            # message, bit 5 is reserved.
            ann_type = 0
            role = 'Cable' if self.head_power_role() else 'Port'
        t = self.head_type()
        
        if self.head_ext() == 1:
            shortm = EXTENDED_TYPES[t] if t in EXTENDED_TYPES else 'EXTENDED???'
        elif self.head_count() == 0:
            if t >= 25 and t <= 31:
                shortm = "reserved"
            else:
                shortm = CTRL_TYPES[t]
        else:
            shortm = DATA_TYPES[t] if t in DATA_TYPES else 'DAT???'

        longm = '(r{:d}) {:s}[{:d}]: {:s}'.format(self.head_rev(), role, self.head_id(), shortm)
        self.putx(0, -1, [ann_type, [longm, shortm]])
        self.text += longm

    def head_ext(self):
        return (self.head >> 15) & 1
        
    def head_id(self):
        return (self.head >> 9) & 7

    def head_power_role(self):
        return (self.head >> 8) & 1

    def head_data_role(self):
        return (self.head >> 5) & 1

    def head_rev(self):
        return ((self.head >> 6) & 3) + 1

    def head_type(self):
        return self.head & 0x1F

    def head_count(self):
        return (self.head >> 12) & 7

    def putx(self, s0, s1, data):
        self.put(self.edges[s0], self.edges[s1], self.out_ann, data)

    def putwarn(self, longm, shortm):
        self.putx(0, -1, [8, [longm, shortm]])

    def compute_crc32(self):
        return zlib.crc32(self.raw)

    def rec_sym(self, i, sym):
        self.putx(i, i+5, [7, SYM_NAME[sym]])

    def get_sym(self, i, rec=True):
        v = (self.bits[i] | (self.bits[i+1] << 1) | (self.bits[i+2] << 2) |
             (self.bits[i+3] << 3) | (self.bits[i+4] << 4))
        sym = DEC4B5B[v]
        if rec:
            self.rec_sym(i, sym)
        return sym

    def get_bytes(self, count):
        # Returns the bytes as one number, the first one in the low bits.
        val = 0
        for shift in range(0, 8 * count, 8):
            i = self.idx
            # Check it's not a truncated packet.
            if len(self.bits) - i <= 10:
                raise TruncatedError()
            # TODO: Check bad symbols.
            val |= (self.get_sym(i) | (self.get_sym(i+5) << 4)) << shift
            self.idx += 10
        self.raw += (val & ((1 << (8 * count)) - 1)).to_bytes(count, 'little')
        return val

    def get_short(self):
        return self.get_bytes(2)

    def get_word(self):
        return self.get_bytes(4)

    def find_corrupted_sop(self, k):
        # Start of packet are valid even if they have only 3 correct symbols
        # out of 4.
        for seq in SOP_SEQUENCES:
            if [k[i] == seq[i] for i in range(len(k))].count(True) >= 3:
                return START_OF_PACKETS[seq]
        return None

    def scan_eop(self):
        for i in range(len(self.bits) - 19):
            k = (self.get_sym(i, rec=False), self.get_sym(i+5, rec=False),
                 self.get_sym(i+10, rec=False), self.get_sym(i+15, rec=False))
            sym = START_OF_PACKETS.get(k, None)
            if not sym:
                sym = self.find_corrupted_sop(k)
            # We have an interesting symbol sequence.
            if sym:
                # Annotate the preamble.
                self.putx(0, i, [1, ['Preamble', '...']])
                # Annotate each symbol.
                self.rec_sym(i, k[0])
                self.rec_sym(i+5, k[1])
                self.rec_sym(i+10, k[2])
                self.rec_sym(i+15, k[3])
                if sym == 'Hard Reset':
                    self.text += 'HRST'
                    return -1 # Hard reset
                elif sym == 'Cable Reset':
                    self.text += 'CRST'
                    return -1 # Cable reset
                else:
                    self.putx(i, i+20, [2, [sym, 'S']])
                    self.sop = sym
                return i+20
        self.putx(0, len(self.bits), [1, ['Junk???', 'XXX']])
        self.text += 'Junk???'
        self.putwarn('No start of packet found', 'XXX')
        return -1 # No Start Of Packet

    def __init__(self):
        self.reset()

    def reset(self):
        self.samplerate = None
        self.idx = 0
        self.packet_seq = 0
        self.previous = 0
        self.startsample = None
        self.bits = []
        self.edges = []
        self.bad = []
        self.half_one = False
        self.start_one = 0
        self.sop = None
        self.raw = b''
        self.stored_pdos = {}
        self.cap_mark = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]

    def metadata(self, key, value):
        if key == srd.SRD_CONF_SAMPLERATE:
            self.samplerate = value
            # 0 is 2 UI, space larger than 1.5x 0 is definitely wrong.
            self.maxbit = self.us2samples(3 * UI_US)
            # Duration threshold between half 1 and 0.
            self.threshold = self.us2samples(THRESHOLD_US)

    def start(self):
        self.out_ann = self.register(srd.OUTPUT_ANN)
        self.out_binary = self.register(srd.OUTPUT_BINARY)
        self.out_bitrate = self.register(
            srd.OUTPUT_META,
            meta=(int, 'Bitrate', 'Bitrate during the packet')
        )

    def us2samples(self, us):
        return int(us * self.samplerate / 1000000)

    def decode_packet(self):
        self.data = []
        self.ext_head = 0
        self.ext_data = []
        self.raw = b'' # All bytes that were read, for the CRC
        self.idx = 0
        self.text = ''

        if len(self.edges) < 50:
            return # Not a real PD packet

        self.packet_seq += 1
        tstamp = float(self.startsample) / self.samplerate
        self.text += '#%-4d (%8.6fms): ' % (self.packet_seq, tstamp*1000)

        self.idx = self.scan_eop()
        if self.idx < 0:
            # Full text trace of the issue.
            self.putx(0, self.idx, [12, [self.text, '...']])
            return # No real packet: ABORT.

        try:
            self.decode_message()
        except TruncatedError:
            self.putwarn('Truncated', '!')

        # Full text trace
        if self.options['fulltext'] == 'yes':
            self.putx(0, self.idx, [12, [self.text, '...']])

        # Meta data for bitrate
        ss, es = self.edges[0], self.edges[-1]
        bitrate = self.samplerate*len(self.bits) / float(es - ss)
        self.put(ss, es, self.out_bitrate, int(bitrate))
        # Raw binary data (BMC decoded)
        self.put(ss, es, self.out_binary, [0, bytes(self.bits)])

    def decode_message(self):
        # Packet header
        self.head = self.get_short()
        self.putx(self.idx-20, self.idx, [3, ['H:%04X' % (self.head), 'HD']])
        self.puthead()

        # Decode data payload
        if self.head_ext() == 1:
            # Extend Header
            self.ext_head = self.get_short()
            self.chunked = (self.ext_head >> 15) & 0x01
            self.chunk_num = (self.ext_head >> 11) & 0x0F
            self.req_chunk = (self.ext_head >> 10) & 0x01
            self.data_size = self.ext_head & 0x01FF

            self.putx(self.idx-20, self.idx, [3, ['Ext H:%04X' % (self.ext_head), 'EXHD']])
            self.put_ext_head(self.idx-20, self.idx)

            # Extended Message, read in pieces of these numbers of bytes
            if self.head_count() == 0:
                # In unchunked messages the number of objects is reserved (0).
                # They are as long as the data size says, without padding.
                size = 0 if self.chunked else self.data_size
                pieces = [4] * (size // 4) + ([size % 4] if size % 4 else [])
            elif self.chunk_num == 0:  # First Part of Extended Message Data
                pieces = [4] * (self.head_count() - 1) + [2]
            else: # Second Part
                pieces = [2] + [4] * (self.head_count() - 1)

            for i, count in enumerate(pieces):
                data = self.get_bytes(count)
                self.ext_data.append(data)
                start = self.idx - 10 * count
                self.putx(start, self.idx,[4, ['[%d]%0*x' % (i, 2 * count, data), 'D%d' % (i)]])
                self.putpayload(start, self.idx, i)

        # Control Message or Data Message
        else:
            start = self.idx
            # An EPR_Request can only be explained with its second object.
            explain_later = self.head_type() == 9
            for i in range(self.head_count()):
                self.data.append(self.get_word())
                self.putx(self.idx-40, self.idx,[4, ['[%d]%08x' % (i, self.data[i]), 'D%d' % (i)]])
                if not explain_later:
                    self.putpayload(self.idx-40, self.idx, i)
            if explain_later:
                for i in range(self.head_count()):
                    self.putpayload(start + 40 * i, start + 40 * (i + 1), i)

        # CRC check 
        ccrc = self.compute_crc32()
        self.crc = self.get_word()
        if self.crc != ccrc:
            self.putwarn('Bad CRC %08x != %08x' % (self.crc, ccrc), 'CRC!')
        self.putx(self.idx-40, self.idx, [5, ['CRC:%08x' % (self.crc), 'CRC']])

        # End of Packet
        if len(self.bits) >= self.idx + 5 and self.get_sym(self.idx) == EOP:
            self.putx(self.idx, self.idx + 5, [6, ['EOP', 'E']])
            self.idx += 5
        else:
            self.putwarn('No EOP', 'EOP!')

    def decode(self):
        if not self.samplerate:
            raise SamplerateError('Cannot decode without samplerate.')
        # A skip of 0 would never come to an end.
        skip = max(1, int(self.samplerate/1e3))
        while True:
            self.wait([{0: 'e'}, {1: 'e'}, {'skip': skip}])

            # First sample of the packet, just record the start date.
            if not self.startsample:
                self.startsample = self.samplenum
                self.previous = self.samplenum
                continue

            diff = self.samplenum - self.previous

            # Large idle: use it as the end of packet.
            if diff > self.maxbit:
                # The last edge of the packet.
                self.edges.append(self.previous)
                # Export the packet.
                self.decode_packet()
                # Reset for next packet.
                self.startsample = self.samplenum
                self.bits = []
                self.edges = []
                self.bad = []
                self.half_one = False
                self.start_one = 0
            else: # Add the bit to the packet.
                is_zero = diff > self.threshold
                if is_zero and not self.half_one:
                    self.bits.append(0)
                    self.edges.append(self.previous)
                elif not is_zero and self.half_one:
                    self.bits.append(1)
                    self.edges.append(self.start_one)
                    self.half_one = False
                elif not is_zero and not self.half_one:
                    self.half_one = True
                    self.start_one = self.previous
                else: # Invalid BMC sequence
                    self.bad.append((self.start_one, self.previous))
                    # TODO: Try to recover.
                    self.bits.append(0)
                    self.edges.append(self.previous)
                    self.half_one = False
            self.previous = self.samplenum
