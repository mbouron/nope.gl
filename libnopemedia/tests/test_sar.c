#include <stdio.h>
#include <stdlib.h>

#include <nopemedia/nopemedia.h>

static int is_expected(int num, int den, int expected_num, int expected_den)
{
    if (!expected_num)
        return num == 0 && den == 1;
    return num > 0 && den > 0 && (long long)num * expected_den == (long long)expected_num * den;
}

int main(int ac, char **av)
{
    if (ac != 4 && ac != 5 && ac != 7 && ac != 8) {
        fprintf(stderr, "Usage: %s <media> <num> <den> [<filters> <frame_num> <frame_den>] [<use_pkt_duration>]\n", av[0]);
        return -1;
    }

    const char *filename = av[1];
    const int num = atoi(av[2]);
    const int den = atoi(av[3]);
    const int expected_frame_num = ac >= 7 ? atoi(av[5]) : num;
    const int expected_frame_den = ac >= 7 ? atoi(av[6]) : den;
    const int use_pkt_duration = ac == 5 || ac == 8 ? atoi(av[ac - 1]) : 0;

    struct nmd_ctx *s = nmd_create(filename);
    if (!s)
        return -1;
    nmd_set_option(s, "auto_hwaccel", 0);
    nmd_set_option(s, "use_pkt_duration", use_pkt_duration);
    if (ac >= 7)
        nmd_set_option(s, "filters", av[4]);

    struct nmd_frame *f;
    int ret = nmd_get_frame(s, 0.0, &f);
    if (ret != NMD_RET_NEWFRAME) {
        fprintf(stderr, "could not get a frame\n");
        nmd_freep(&s);
        return -1;
    }
    const int frame_num = f->sample_aspect_ratio[0];
    const int frame_den = f->sample_aspect_ratio[1];
    nmd_frame_releasep(&f);

    struct nmd_info info;
    ret = nmd_get_info(s, &info);
    nmd_freep(&s);
    if (ret < 0) {
        fprintf(stderr, "could not get media info\n");
        return -1;
    }

    if (!is_expected(frame_num, frame_den, expected_frame_num, expected_frame_den)) {
        fprintf(stderr, "frame sample aspect ratio is %d:%d, expected %d:%d\n",
                frame_num, frame_den, expected_frame_num, expected_frame_den);
        return -1;
    }
    if (!is_expected(info.sample_aspect_ratio[0], info.sample_aspect_ratio[1], num, den)) {
        fprintf(stderr, "info sample aspect ratio is %d:%d, expected %d:%d\n",
                info.sample_aspect_ratio[0], info.sample_aspect_ratio[1], num, den);
        return -1;
    }

    return 0;
}
