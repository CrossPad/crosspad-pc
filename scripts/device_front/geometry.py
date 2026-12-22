"""The front of the CrossPad in millimetres and where it lands in the window.

The one copy of these numbers for the picture; compose.py writes the ones the
simulator needs into src/stm32_emu/front/FrontGeometry.hpp.

Model frame: x right, y up (towards the screen edge), origin at the centre of
the four corner screws.
"""
WIN_W, WIN_H = 800, 942                  # room for the cables above and on the left
LCD_X, LCD_Y, LCD_W, LCD_H = 260, 155, 320, 240
ACTIVE_W_MM = 46.75                      # 320 px: 6.845 px/mm
# The panel sits in the middle of the window cut in the top board, as on the
# device (the model has its active area 3.5 mm lower, behind the board).
ACTIVE_LEFT_MM, ACTIVE_TOP_MM = -23.375, 51.53
PPMM = LCD_W / ACTIVE_W_MM

BODY_W_MM, BODY_H_MM = 82.0, 114.0       # the two front boards
BODY_CORNER_MM = 8.0

PAD_X_MM = (-22.5, -7.5, 7.5, 22.5)      # columns, left to right
PAD_Y_MM = (-1.0, -16.0, -31.0, -46.0)   # rows, top to bottom
PAD_MM, PAD_CORNER_MM = 10.0, 1.7        # the cap seen through its hole
KNOB_MM, KNOB_X_MM, KNOB_Y_MM = 13.0, 30.5, 31.0

# Screw heads seen from the front, black hex sockets: (x, y, turned by degrees). The four between
# the pads sit below the board and catch less light.
SCREWS = ((-35, 51, 8), (35, 51, -21), (-35, 11, 33), (35, 11, 3), (-35, -51, -14), (35, -51, 27))
PAD_SCREWS = ((-15, -8.5, 19), (15, -8.5, -9), (-15, -38.5, -31), (15, -38.5, 12))

# The walls' own screws, two in each: how far from the middle, and how thick
# the head is
WALL_SCREW_X_MM, WALL_SCREW_Y_MM = 28.5, 44.5
WALL_SCREW_HEAD_MM = 0.6

# Connectors, on the side walls: (x, y) in the model frame
JACK_TOP_X_MM = {'in1': -22.5, 'in2': -11.0, 'usb': 0.0, 'midi_in': 11.0, 'midi_out': 22.5}
JACK_LEFT_Y_MM = {'out2': 38.5, 'out1': 26.0}     # OUT 1/2 is the lower jack, as on the case
# The second USB-C and the I2C socket (JST SH) are one above the other on the
# same spot of the wall, y = 2.5. Drawn a little apart, or a plug would hide the
# other socket.
JACK_LEFT_Y_MM |= {'i2c': 7.4, 'usb2': -1.4}
POWER_Y_MM = 21.0
SDCARD_X_MM = 6.5
RESET_X_MM = 17.4                        # the pinhole in the bottom wall

def win_x(mm):
    return LCD_X + (mm - ACTIVE_LEFT_MM) * PPMM

def win_y(mm):
    return LCD_Y + (ACTIVE_TOP_MM - mm) * PPMM

def model_xy(px, py):
    return ACTIVE_LEFT_MM + (px - LCD_X) / PPMM, ACTIVE_TOP_MM - (py - LCD_Y) / PPMM
