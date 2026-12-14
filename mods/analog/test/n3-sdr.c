// SPDX-License-Identifier: AGPL-3.0-or-later
/* Linux linker fixture: the sample stream comes from stdin. All actual
 * device opens, unexpected ioctls and configuration writes fail the test. */
#include <assert.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int scenario(const char *name) {
    return !strcmp(getenv("N3_TEST"), name);
}

int __wrap_open(const char *path, int flags, ...) {
    assert(!strcmp(path, N3_SOURCE));
    assert(flags == (O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
    return scenario("absent") ? -1 : STDIN_FILENO;
}

int __wrap_fstat(int fd, struct stat *s) {
    assert(fd == STDIN_FILENO);
    s->st_mode = scenario("file") ? S_IFREG : S_IFCHR;
    return 0;
}

int __wrap_ioctl(int fd, unsigned long cmd, ...) {
    assert(fd == STDIN_FILENO);
    va_list ap;
    va_start(ap, cmd);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    switch (cmd) {
    case VIDIOC_QUERYCAP: {
        struct v4l2_capability *c = arg;
        strcpy((char *)c->bus_info, scenario("external") ? "usb:test" : "platform:test");
        c->device_caps = V4L2_CAP_SDR_CAPTURE | V4L2_CAP_TUNER | V4L2_CAP_READWRITE;
        c->capabilities = c->device_caps | V4L2_CAP_DEVICE_CAPS;
        if (scenario("stream-only")) c->device_caps &= ~V4L2_CAP_READWRITE;
        break;
    }
    case VIDIOC_G_FMT: {
        struct v4l2_format *f = arg;
        assert(f->type == V4L2_BUF_TYPE_SDR_CAPTURE);
        f->fmt.sdr.pixelformat = scenario("CS8") ? V4L2_SDR_FMT_CS8 :
                                 scenario("CU16") ? V4L2_SDR_FMT_CU16LE :
                                 scenario("bad-format") ? 0 : V4L2_SDR_FMT_CU8;
        f->fmt.sdr.buffersize = scenario("oversize") ? N3_MAX_BUFFER + 1 : 24580;
        break;
    }
    case VIDIOC_G_TUNER: {
        struct v4l2_tuner *t = arg;
        assert(!t->index);
        t->type = scenario("rf") ? V4L2_TUNER_RF : V4L2_TUNER_SDR;
        t->capability = scenario("low") ? V4L2_TUNER_CAP_LOW : V4L2_TUNER_CAP_1HZ;
        break;
    }
    case VIDIOC_G_FREQUENCY: {
        struct v4l2_frequency *f = arg;
        assert(!f->tuner && f->type == V4L2_TUNER_SDR);
        const char *hz = getenv("TEST_SDR_HZ");
        unsigned rate = hz ? (unsigned)strtoul(hz, NULL, 10) : N3_RATE;
        f->frequency = scenario("low") ? rate * 2 / 125 : scenario("bad-rate") ? 0 : rate;
        break;
    }
    default: abort();
    }
    return 0;
}
