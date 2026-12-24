#include "bk_private/bk_init.h"
#include "web_audio.h"

int main(void)
{
    bk_init();
    web_audio_start();
    return 0;
}
