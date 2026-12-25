##
## This file is part of the libsigrokdecode project.
##
## Copyright (C) 2016 fenugrec <fenugrec users.sourceforge.net>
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
This protocol decoder decodes the commands of SPI flash chips, with their
addresses, dummy cycles and data, on one, two or four data lines (SPI, Dual SPI
and Quad SPI).

CLK and IO0 are required. IO1 is needed to show the data that the flash sends,
IO2 and IO3 for all that is sent on four lines. With CS# the first byte after
CS# is asserted is taken for the command. Without it the decoder can't see where
a read ends.
'''

from .pd import Decoder
