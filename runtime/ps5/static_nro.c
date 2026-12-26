#include "module.h"

/* Each NRO has a complete, statically linked module record. Its guest image
 * is mapped by the common loader when the game requests it. */
const RtModule *rt_ps4_load_nro_code(const RtModule *module) { return module; }
