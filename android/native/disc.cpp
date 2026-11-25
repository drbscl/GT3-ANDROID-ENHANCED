#include "platform/disc.h"
#include "platform/disc_image.h"

namespace disc {

uint64_t size()
{
    return disc_image::volume_size();
}

bool read_bytes(uint64_t offset, void *buf, uint32_t bytes)
{
    return disc_image::read_volume(offset, buf, bytes);
}

} // namespace disc
