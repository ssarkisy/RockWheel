/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
 * KIND, either express or implied.
 *
 ****************************************************************************/

/* The file ahead of a playing video (video_reader.h): a ring where the byte at
   file offset f is at f % size, followed by room for the end of a packet that
   wraps. Threads switch only where they wait, so nothing here is locked; what
   can change over a read is looked at again after it. */

#include "plugin.h"
#include "video_reader.h"

#define STEP        (64u * 1024u)       /* a read */
/* Kept behind the pictures, for the sound of the same time */
#define BEHIND      (1024u * 1024u)
/* Read before a place gone to, as the sound can lie there */
#define BEFORE      (2 * STEP)
#define FIRST       (1024u * 1024u)
/* Less than this left unread wakes the disk: 8 s of the largest video */
#define LOW         (2048u * 1024u)
/* So far past what is read a place is waited for, not gone to; not more than
   BEHIND, as what is kept starts so far behind that place */
#define NEAR        BEHIND

static struct
{
    bool open, quit;
    int fd;
    uint32_t fd_at;             /* the file's position, or UINT32_MAX */
    uint32_t file_size;
    uint8_t *ring;
    uint32_t size;              /* a multiple of STEP */

    uint32_t tail, head;        /* what the ring has of the file */
    uint32_t wanted;            /* the pictures' place in it */
    uint32_t epoch;             /* of the ring's contents: another after a
                                   seek out of them */
    bool first;
    bool filling, failed;
    bool missed;                /* the sound read for itself */

    struct semaphore wake;
    unsigned int thread;
} reader;

static long reader_stack[(DEFAULT_STACK_SIZE + 0x800) / sizeof(long)];

/* Reads a step. False once there is nothing to read for now. */
static bool read_step(void)
{
    const uint32_t epoch = reader.epoch, at = reader.head;
    const uint32_t keep = MAX(reader.wanted - MIN(reader.wanted, BEHIND),
                              reader.tail);
    const uint32_t part = at % STEP;
    const uint32_t n = MIN(STEP - part, reader.file_size - at);

    if (n == 0 || at + (uint64_t)n - keep > reader.size
        || (reader.first && at > reader.wanted
            && at - reader.wanted >= FIRST))
        return false;
    if (at + (uint64_t)n > reader.size)
        reader.tail = MAX(reader.tail, at + n - reader.size);
    if (reader.fd_at != at && rb->lseek(reader.fd, at, SEEK_SET) < 0)
        reader.failed = true;
    else
    {
        const ssize_t got = rb->read(reader.fd, reader.ring + at % reader.size,
                                     n);
        reader.fd_at = got > 0 ? at + got : UINT32_MAX;
        if (epoch != reader.epoch)
            return true;
        if (got > 0)
            reader.head += got;
        else
            reader.failed = true;
    }
    return !reader.failed;
}

static void reader_thread(void)
{
    while (!reader.quit)
    {
        rb->semaphore_wait(&reader.wake, TIMEOUT_BLOCK);
        if (reader.quit)
            break;
        reader.filling = true;
#ifdef HAVE_SCHEDULER_BOOSTCTRL
        rb->trigger_cpu_boost();
#endif
        while (!reader.quit && read_step())
            ;
        reader.filling = false;
#ifdef HAVE_SCHEDULER_BOOSTCTRL
        rb->cancel_cpu_boost();
#endif
        /* unless the sound lies elsewhere in the file: it would wake it */
        if (!reader.quit && !reader.first && !reader.missed)
            rb->storage_sleep();
        reader.missed = false;
    }
    rb->thread_exit();
}

bool video_reader_start(const char *path, uint32_t file_size, void *buffer,
                        size_t size)
{
    rb->memset(&reader, 0, sizeof(reader));
    if (size < VIDEO_READER_MIN)
        return false;
    reader.ring = buffer;
    reader.size = (size - VIDEO_READER_PACKET) & ~(STEP - 1);
    reader.file_size = file_size;
    reader.first = true;
    reader.fd = rb->open(path, O_RDONLY);
    if (reader.fd < 0)
        return false;
    rb->semaphore_init(&reader.wake, 1, 0);
    reader.thread = rb->create_thread(reader_thread, reader_stack,
                                      sizeof(reader_stack), 0, "video reader"
                                      IF_PRIO(, PRIORITY_BUFFERING)
                                      IF_COP(, CPU));
    if (reader.thread == 0)
    {
        rb->close(reader.fd);
        return false;
    }
    reader.open = true;
    return true;
}

void video_reader_stop(void)
{
    if (!reader.open)
        return;
    reader.open = false;
    reader.quit = true;
    rb->semaphore_release(&reader.wake);
    rb->thread_wait(reader.thread);
    rb->close(reader.fd);
}

void video_reader_first(void)
{
    reader.first = true;
}

void video_reader_all(void)
{
    if (!reader.first)
        return;
    reader.first = reader.missed = false;
    rb->semaphore_release(&reader.wake);
}

void video_reader_seek(uint32_t offset)
{
    offset = MIN(offset, reader.file_size);
    if (offset < reader.tail
        || (offset > reader.head && offset - reader.head > NEAR))
    {
        reader.tail = reader.head = (offset - MIN(offset, BEFORE))
                                    & ~(STEP - 1);
        reader.epoch++;
        reader.failed = false;
    }
    reader.wanted = offset;
    if (!reader.filling && !reader.failed && reader.head < reader.file_size
        && (offset > reader.head
            || reader.head - offset < (reader.first ? FIRST : LOW)))
        rb->semaphore_release(&reader.wake);
}

const uint8_t *video_reader_packet(uint32_t offset, uint32_t size,
                                   bool *failed)
{
    *failed = size == 0 || size > VIDEO_READER_PACKET
              || offset > reader.file_size
              || size > reader.file_size - offset;
    if (*failed)
        return NULL;
    video_reader_seek(offset);
    if (offset < reader.tail || offset > reader.head
        || reader.head - offset < size)
    {
        *failed = reader.failed;
        return NULL;
    }
    const uint32_t at = offset % reader.size;
    if (at + size > reader.size)
        rb->memcpy(reader.ring + reader.size, reader.ring,
                   at + size - reader.size);
    return reader.ring + at;
}

bool video_reader_copy(uint32_t offset, void *to, uint32_t size)
{
    while (reader.open && reader.filling && offset >= reader.tail
           && (offset > reader.head || reader.head - offset < size)
           && offset + (uint64_t)size - reader.head <= NEAR)
        rb->sleep(1);
    if (!reader.open || offset < reader.tail || offset > reader.head
        || reader.head - offset < size)
    {
        reader.missed = true;
        return false;
    }

    const uint32_t at = offset % reader.size;
    const uint32_t part = MIN(size, reader.size - at);
    rb->memcpy(to, reader.ring + at, part);
    rb->memcpy((uint8_t *)to + part, reader.ring, size - part);
    return true;
}
