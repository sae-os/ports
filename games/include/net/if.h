/* SaeOS does not number its network interfaces. */
#pragma once

static inline unsigned if_nametoindex(const char *name)
{
    (void)name;
    return 0;
}
