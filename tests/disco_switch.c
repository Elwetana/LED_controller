/* Exercise partial packets, silence, timeout and live mode changes without hardware. */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "disco_input.h"

int main(void)
{
    struct sockaddr_un dest = { .sun_family = AF_UNIX };
    const char* path = getenv("DISCO_SOCKET");
    assert(path && strlen(path) < sizeof(dest.sun_path));
    strcpy(dest.sun_path, path);
    int sender = socket(AF_UNIX, SOCK_DGRAM, 0);
    assert(sender >= 0);
    int16_t block[DISCO_FRAMES * DISCO_CHANNELS] = {0};
    int16_t silence[DISCO_FRAMES * DISCO_CHANNELS] = {0};
    int reset = 0;
    setenv("DISCO_PCM", "null", 1);
    DiscoInput_select(DISCO_AUTO);
    assert(DiscoInput_read(block, 1, &reset) && reset);
    for (int i = 0; i < 3; ++i)
    {
        uint64_t now = (i + 1) * 1000000000ULL;
        size_t half = sizeof(silence) / 2;
        assert(sendto(sender, silence, half, 0, (struct sockaddr*)&dest, sizeof(dest)) == (ssize_t)half);
        assert(!DiscoInput_read(block, now, &reset));
        assert(sendto(sender, silence, half, 0, (struct sockaddr*)&dest, sizeof(dest)) == (ssize_t)half);
        assert(DiscoInput_read(block, now, &reset));
        assert(reset == (i == 0));
        assert(!memcmp(block, silence, sizeof(block)));
    }
    assert(!DiscoInput_read(block, 4499000000ULL, &reset));
    assert(DiscoInput_read(block, 4500000000ULL, &reset) && reset);
    DiscoInput_select(DISCO_DIGITAL);
    assert(!DiscoInput_read(block, 7000000000ULL, &reset));
    DiscoInput_select(DISCO_LINE);
    assert(access(path, F_OK) != 0);
    assert(DiscoInput_read(block, 7000000001ULL, &reset) && reset);
    DiscoInput_close();
    close(sender);
    return 0;
}
