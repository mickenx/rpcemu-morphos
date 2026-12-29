/*
  RPCEmu - An Acorn system emulator

  Blank floppy disc images

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 2 of the License, or
  (at your option) any later version.
*/

#ifndef DISC_BLANK_H
#define DISC_BLANK_H

/* The order is that of the menu in muimain.c */
#define DISC_BLANK_TYPES 5

extern const char *disc_blank_extension(int type);
extern int disc_blank_create(const char *fn, int type);

#endif /* DISC_BLANK_H */
