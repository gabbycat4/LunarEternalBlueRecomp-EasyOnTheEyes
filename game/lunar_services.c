/* Title-owned services hook required by the engine's native runner.
 * Vay installs none yet (Sonic CD uses it for faster resident loading). */
#include "standalone_services.h"
void segacd_standalone_services_install(SegaCDMachine *machine, const SegaCDImage *image)
{
    (void)machine; (void)image;
}
