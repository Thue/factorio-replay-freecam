// When a replay is loaded, BlueprintLibrary::onPlayerJoinGame sets BlueprintShelf::synchronised to false, until the player's blueprint library
// arrives: recorded in the first seconds of the replay. After a checkpoint it does not arrive again, so blueprints from the library would do
// nothing and the replay would desynchronise. The checkpoint has the right value, so that one instruction is left out while loading it.
#pragma once
#include <cstdint>
#include <cstring>
// mov byte [reg+member], 0 or a register. Returns its length and sets `p` to it, or 0.
inline int find_reset(uint8_t *&p, size_t size, int member) {
  for (uint8_t *q = p, *end = p + size - 8; q < end; q++) {
    if (q[0] == 0xcc && q[1] == 0xcc && q[2] == 0xcc) break;                       // the end of the function (Windows)
    int rex = (q[0] & 0xf0) == 0x40; const uint8_t *o = q + rex;
    if ((o[1] >> 6) != 1 || (o[1] & 7) == 4 || o[2] != member) continue;
    if (o[0] == 0xc6 && !(o[1] & 0x38) && o[3] == 0) return p = q, rex + 4;
    if (o[0] == 0x88) return p = q, rex + 3;
  }
  return 0;
}
