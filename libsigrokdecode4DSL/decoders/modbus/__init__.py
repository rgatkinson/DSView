##
## This file is part of the libsigrokdecode project.
##
## Copyright (C) 2014 Bart de Waal <bart@waalamo.com>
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

'''
This decoder stacks on top of the 'uart' PD and decodes Modbus RTU,
a protocol with a single a client and one or more servers.

By default the RX channel, the only one that the '1:uart' PD has, is checked for
both client->server and server->client communication. Each message is then shown
in both rows, with errors in the wrong one. If the signal only carries one of
the two, set the channel of the other one to TX.
'''

from .pd import Decoder
