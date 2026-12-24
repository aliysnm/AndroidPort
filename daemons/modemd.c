#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>

enum {
    REQ_GET_SIM_STATUS = 1,
    REQ_GET_CURRENT_CALLS = 9,
    REQ_DIAL = 10,
    REQ_GET_IMSI = 11,
    REQ_HANGUP = 12,
    REQ_HANGUP_BACKGROUND = 13,
    REQ_HANGUP_FOREGROUND = 14,
    REQ_SWITCH = 15,
    REQ_CONFERENCE = 16,
    REQ_UDUB = 17,
    REQ_LAST_FAIL_CAUSE = 18,
    REQ_SIGNAL_STRENGTH = 19,
    REQ_VOICE_REGISTRATION = 20,
    REQ_DATA_REGISTRATION = 21,
    REQ_OPERATOR = 22,
    REQ_RADIO_POWER = 23,
    REQ_DTMF = 24,
    REQ_GET_CLIR = 31,
    REQ_SET_CLIR = 32,
    REQ_QUERY_CALL_WAITING = 35,
    REQ_SET_CALL_WAITING = 36,
    REQ_SMS_ACK = 37,
    REQ_GET_IMEI = 38,
    REQ_GET_IMEISV = 39,
    REQ_ANSWER = 40,
    REQ_QUERY_FACILITY_LOCK = 42,
    REQ_NETWORK_SELECTION_MODE = 45,
    REQ_SET_NETWORK_AUTOMATIC = 46,
    REQ_DTMF_START = 49,
    REQ_DTMF_STOP = 50,
    REQ_BASEBAND_VERSION = 51,
    REQ_SEPARATE = 52,
    REQ_SET_MUTE = 53,
    REQ_GET_MUTE = 54,
    REQ_SCREEN_STATE = 61,
    REQ_SET_SUPP_SVC = 62,
    REQ_SET_NETWORK_TYPE = 73,
    REQ_GET_NETWORK_TYPE = 74,
    REQ_DEVICE_IDENTITY = 98,
    REQ_STK_RUNNING = 103,
    REQ_VOICE_RADIO_TECH = 108
};

enum {
    UNSOL_RADIO_STATE = 1000,
    UNSOL_CALL_STATE = 1001,
    UNSOL_NETWORK_STATE = 1002,
    UNSOL_SIGNAL_STRENGTH = 1009,
    UNSOL_CALL_RING = 1018,
    UNSOL_SIM_STATUS = 1019,
    UNSOL_CONNECTED = 1034
};

enum { CALL_ACTIVE, CALL_HOLDING, CALL_DIALING, CALL_ALERTING, CALL_INCOMING, CALL_WAITING };

#define MAX_CALLS 6
#define TICK_US 20000
#define ALERT_TICKS 60
#define TICKS_PER_SECOND 50
#define RING_TICKS 150
#define ERROR_NOT_SUPPORTED 6
#define CONFIG_PATH "/data/modem.conf"

typedef struct {
    int used;
    int state;
    int incoming;
    int age;
    char number[64];
    char name[64];
} Call;

typedef struct {
    unsigned char data[2048];
    int size;
} Parcel;

typedef struct {
    int enabled;
    int signal;
    int tech;
    int answer_after;
    char name[64];
    char code[8];
} Config;

static Config config;
static Call calls[MAX_CALLS];
static int radio_on;
static int radio_wanted;
static int muted;
static int phone = -1;
static int link_broken;

static pthread_mutex_t queue_lock = PTHREAD_MUTEX_INITIALIZER;
static char queue[8][192];
static int queued;

static void put_int(Parcel *p, int32_t value)
{
    if (p->size + 4 > (int) sizeof(p->data))
        return;
    memcpy(p->data + p->size, &value, 4);
    p->size += 4;
}

static uint32_t next_codepoint(const unsigned char **cursor)
{
    const unsigned char *s = *cursor;
    uint32_t c = *s++;
    int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (extra)
        c &= 0x3F >> extra;
    while (extra-- && (*s & 0xC0) == 0x80)
        c = (c << 6) | (*s++ & 0x3F);
    *cursor = s;
    return c;
}

static void put_string(Parcel *p, const char *text)
{
    const unsigned char *cursor = (const unsigned char *) text;
    uint16_t units[128];
    int count = 0, bytes;
    if (!text) {
        put_int(p, -1);
        return;
    }
    while (*cursor && count < 126) {
        uint32_t c = next_codepoint(&cursor);
        if (c >= 0x10000) {
            c -= 0x10000;
            units[count++] = (uint16_t) (0xD800 + (c >> 10));
            units[count++] = (uint16_t) (0xDC00 + (c & 0x3FF));
        } else {
            units[count++] = (uint16_t) c;
        }
    }
    units[count] = 0;
    put_int(p, count);
    bytes = ((count + 1) * 2 + 3) & ~3;
    if (p->size + bytes > (int) sizeof(p->data))
        return;
    memset(p->data + p->size, 0, bytes);
    memcpy(p->data + p->size, units, (count + 1) * 2);
    p->size += bytes;
}

static void send_frame(const Parcel *p)
{
    unsigned char frame[sizeof(p->data) + 4];
    int total = p->size + 4, done = 0;
    if (phone < 0 || link_broken)
        return;
    frame[0] = (unsigned char) (p->size >> 24);
    frame[1] = (unsigned char) (p->size >> 16);
    frame[2] = (unsigned char) (p->size >> 8);
    frame[3] = (unsigned char) p->size;
    memcpy(frame + 4, p->data, p->size);
    while (done < total) {
        int n = send(phone, frame + done, total - done, 0);
        if (n <= 0) {
            link_broken = 1;
            return;
        }
        done += n;
    }
}

static void notify(int code)
{
    Parcel p = { .size = 0 };
    put_int(&p, 1);
    put_int(&p, code);
    send_frame(&p);
}

static void notify_value(int code, int value)
{
    Parcel p = { .size = 0 };
    put_int(&p, 1);
    put_int(&p, code);
    put_int(&p, value);
    send_frame(&p);
}

static int number_in(const char *text, int low, int high, int fallback)
{
    int value = *text ? atoi(text) : fallback;
    return value < low || value > high ? fallback : value;
}

static void load_config(void)
{
    char line[160];
    FILE *f;
    config.enabled = 1;
    config.signal = 31;
    config.tech = 3;
    config.answer_after = 5;
    strcpy(config.name, "Android");
    strcpy(config.code, "28699");
    f = fopen(CONFIG_PATH, "r");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        char *value = strchr(line, '=');
        if (!value)
            continue;
        *value++ = 0;
        value[strcspn(value, "\r\n")] = 0;
        if (!strcmp(line, "enabled"))
            config.enabled = number_in(value, 0, 1, 1);
        else if (!strcmp(line, "signal"))
            config.signal = number_in(value, 0, 31, 31);
        else if (!strcmp(line, "network"))
            config.tech = number_in(value, 1, 19, 3);
        else if (!strcmp(line, "answer_after"))
            config.answer_after = number_in(value, 0, 600, 5);
        else if (!strcmp(line, "operator") && *value)
            snprintf(config.name, sizeof(config.name), "%s", value);
        else if (!strcmp(line, "code") && strlen(value) >= 5 && strlen(value) <= 6
                 && strspn(value, "0123456789") == strlen(value))
            strcpy(config.code, value);
    }
    fclose(f);
}

static void put_signal(Parcel *p)
{
    static const int values[] = { 99, -1, -1, -1, -1, -1, 99, 0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF };
    unsigned int i;
    put_int(p, config.signal);
    for (i = 0; i < sizeof(values) / sizeof(values[0]); i++)
        put_int(p, values[i]);
}

static void announce_radio(void)
{
    Parcel p = { .size = 0 };
    notify_value(UNSOL_RADIO_STATE, radio_on ? 10 : 0);
    if (!radio_on)
        return;
    notify(UNSOL_SIM_STATUS);
    notify(UNSOL_NETWORK_STATE);
    put_int(&p, 1);
    put_int(&p, UNSOL_SIGNAL_STRENGTH);
    put_signal(&p);
    send_frame(&p);
}

static Call *find_state(int state)
{
    int i;
    for (i = 0; i < MAX_CALLS; i++) {
        if (calls[i].used && calls[i].state == state)
            return &calls[i];
    }
    return NULL;
}

static void change_all(int from, int to)
{
    int i;
    for (i = 0; i < MAX_CALLS; i++) {
        if (calls[i].used && calls[i].state == from)
            calls[i].state = to;
    }
}

static int drop_state(int state)
{
    int i, dropped = 0;
    for (i = 0; i < MAX_CALLS; i++) {
        if (calls[i].used && calls[i].state == state) {
            calls[i].used = 0;
            dropped++;
        }
    }
    return dropped;
}

static void add_call(int state, int incoming, const char *number, const char *name)
{
    int i;
    for (i = 0; i < MAX_CALLS; i++) {
        if (calls[i].used)
            continue;
        memset(&calls[i], 0, sizeof(calls[i]));
        calls[i].used = 1;
        calls[i].state = state;
        calls[i].incoming = incoming;
        snprintf(calls[i].number, sizeof(calls[i].number), "%s", number);
        snprintf(calls[i].name, sizeof(calls[i].name), "%s", name);
        return;
    }
}

static void put_calls(Parcel *p)
{
    int i, count = 0;
    for (i = 0; i < MAX_CALLS; i++)
        count += calls[i].used;
    put_int(p, count);
    for (i = 0; i < MAX_CALLS; i++) {
        if (!calls[i].used)
            continue;
        put_int(p, calls[i].state);
        put_int(p, i + 1);
        put_int(p, calls[i].number[0] == '+' ? 145 : 129);
        put_int(p, 0);
        put_int(p, calls[i].incoming);
        put_int(p, 0);
        put_int(p, 1);
        put_int(p, 0);
        put_string(p, calls[i].number);
        put_int(p, 0);
        put_string(p, calls[i].name);
        put_int(p, 1);
        put_int(p, 0);
    }
}

static void put_sim(Parcel *p)
{
    put_int(p, 1);
    put_int(p, 3);
    put_int(p, 0);
    put_int(p, -1);
    put_int(p, -1);
    put_int(p, 1);
    put_int(p, 2);
    put_int(p, 5);
    put_int(p, 2);
    put_string(p, "a0000000871002");
    put_string(p, "USIM");
    put_int(p, 0);
    put_int(p, 3);
    put_int(p, 3);
}

static void put_ints(Parcel *p, int count, int first, int second)
{
    put_int(p, count);
    put_int(p, first);
    if (count > 1)
        put_int(p, second);
}

static void put_strings(Parcel *p, int count, const char *const *items)
{
    int i;
    put_int(p, count);
    for (i = 0; i < count; i++)
        put_string(p, items[i]);
}

static int read_int(const unsigned char *data, int size, int offset)
{
    int32_t value = 0;
    if (offset + 4 <= size)
        memcpy(&value, data + offset, 4);
    return value;
}

static void read_number(const unsigned char *data, int size, int offset, char *out, int capacity)
{
    int length = read_int(data, size, offset), i, used = 0;
    offset += 4;
    for (i = 0; i < length && used < capacity - 1 && offset + 2 <= size; i++, offset += 2) {
        if (data[offset + 1] == 0 && strchr("0123456789+*#,;", data[offset]))
            out[used++] = (char) data[offset];
    }
    out[used] = 0;
}

static void handle_request(const unsigned char *data, int size)
{
    static const char *const data_registration[] = { "0", "0", "0", "0", "0", "1" };
    static const char *const identity[] = { "000000000000000", "00", "", "" };
    Parcel reply = { .size = 0 };
    int request = read_int(data, size, 0);
    int serial = read_int(data, size, 4);
    int error = 0, calls_changed = 0, radio_changed = 0, value;
    char number[64], tech[8], imsi[20];
    const char *registration[] = { "1", "00C3", "0000ABCD", tech };
    const char *operator_names[] = { config.name, config.name, config.code };
    Call *call;

    snprintf(tech, sizeof(tech), "%d", config.tech);
    put_int(&reply, 0);
    put_int(&reply, serial);
    put_int(&reply, 0);
    switch (request) {
    case REQ_GET_SIM_STATUS:
        put_sim(&reply);
        break;
    case REQ_GET_CURRENT_CALLS:
        put_calls(&reply);
        break;
    case REQ_DIAL:
        read_number(data, size, 8, number, sizeof(number));
        change_all(CALL_ACTIVE, CALL_HOLDING);
        add_call(CALL_DIALING, 0, number, "");
        calls_changed = 1;
        break;
    case REQ_HANGUP:
        value = read_int(data, size, 12) - 1;
        if (value >= 0 && value < MAX_CALLS)
            calls[value].used = 0;
        calls_changed = 1;
        break;
    case REQ_HANGUP_BACKGROUND:
    case REQ_UDUB:
        if (!drop_state(CALL_INCOMING) && !drop_state(CALL_WAITING))
            drop_state(CALL_HOLDING);
        calls_changed = 1;
        break;
    case REQ_HANGUP_FOREGROUND:
        drop_state(CALL_ACTIVE);
        drop_state(CALL_DIALING);
        drop_state(CALL_ALERTING);
        if (find_state(CALL_WAITING))
            change_all(CALL_WAITING, CALL_ACTIVE);
        else
            change_all(CALL_HOLDING, CALL_ACTIVE);
        calls_changed = 1;
        break;
    case REQ_SWITCH:
        call = find_state(CALL_WAITING);
        if (call) {
            change_all(CALL_ACTIVE, CALL_HOLDING);
            call->state = CALL_ACTIVE;
        } else {
            int i;
            for (i = 0; i < MAX_CALLS; i++) {
                if (calls[i].used && calls[i].state == CALL_ACTIVE)
                    calls[i].state = CALL_HOLDING;
                else if (calls[i].used && calls[i].state == CALL_HOLDING)
                    calls[i].state = CALL_ACTIVE;
            }
        }
        calls_changed = 1;
        break;
    case REQ_CONFERENCE:
        change_all(CALL_HOLDING, CALL_ACTIVE);
        calls_changed = 1;
        break;
    case REQ_ANSWER:
        change_all(CALL_INCOMING, CALL_ACTIVE);
        calls_changed = 1;
        break;
    case REQ_LAST_FAIL_CAUSE:
        put_ints(&reply, 1, 16, 0);
        break;
    case REQ_SIGNAL_STRENGTH:
        put_signal(&reply);
        break;
    case REQ_VOICE_REGISTRATION:
        put_strings(&reply, 4, registration);
        break;
    case REQ_DATA_REGISTRATION:
        put_strings(&reply, 6, data_registration);
        break;
    case REQ_OPERATOR:
        put_strings(&reply, 3, operator_names);
        break;
    case REQ_RADIO_POWER:
        radio_wanted = read_int(data, size, 12) != 0;
        value = radio_wanted && config.enabled;
        radio_changed = value != radio_on;
        radio_on = value;
        break;
    case REQ_GET_IMSI:
        snprintf(imsi, sizeof(imsi), "%s0000000000", config.code);
        imsi[15] = 0;
        put_string(&reply, imsi);
        break;
    case REQ_GET_IMEI:
        put_string(&reply, identity[0]);
        break;
    case REQ_GET_IMEISV:
        put_string(&reply, identity[1]);
        break;
    case REQ_DEVICE_IDENTITY:
        put_strings(&reply, 4, identity);
        break;
    case REQ_BASEBAND_VERSION:
        put_string(&reply, getenv("ANDROIDPORT_BUILD") ? getenv("ANDROIDPORT_BUILD") : "Virtual modem");
        break;
    case REQ_GET_CLIR:
        put_ints(&reply, 2, 0, 0);
        break;
    case REQ_QUERY_CALL_WAITING:
        put_ints(&reply, 2, 1, 1);
        break;
    case REQ_QUERY_FACILITY_LOCK:
    case REQ_NETWORK_SELECTION_MODE:
    case REQ_GET_NETWORK_TYPE:
        put_ints(&reply, 1, 0, 0);
        break;
    case REQ_VOICE_RADIO_TECH:
        put_ints(&reply, 1, 3, 0);
        break;
    case REQ_GET_MUTE:
        put_ints(&reply, 1, muted, 0);
        break;
    case REQ_SET_MUTE:
        muted = read_int(data, size, 12) != 0;
        break;
    case REQ_DTMF:
    case REQ_DTMF_START:
    case REQ_DTMF_STOP:
    case REQ_SEPARATE:
    case REQ_SET_CLIR:
    case REQ_SET_CALL_WAITING:
    case REQ_SMS_ACK:
    case REQ_SET_NETWORK_AUTOMATIC:
    case REQ_SCREEN_STATE:
    case REQ_SET_SUPP_SVC:
    case REQ_SET_NETWORK_TYPE:
    case REQ_STK_RUNNING:
        break;
    default:
        error = ERROR_NOT_SUPPORTED;
        break;
    }
    memcpy(reply.data + 8, &error, 4);
    send_frame(&reply);
    if (calls_changed)
        notify(UNSOL_CALL_STATE);
    if (radio_changed)
        announce_radio();
}

static void reload(void)
{
    int was_on = radio_on;
    load_config();
    radio_on = radio_wanted && config.enabled;
    if (was_on && !radio_on) {
        memset(calls, 0, sizeof(calls));
        notify(UNSOL_CALL_STATE);
    }
    announce_radio();
}

static void run_command(char *line)
{
    char *number, *name;
    if (!strcmp(line, "reload")) {
        reload();
        return;
    }
    if (!strcmp(line, "hangup")) {
        memset(calls, 0, sizeof(calls));
        notify(UNSOL_CALL_STATE);
        return;
    }
    if (strncmp(line, "call ", 5))
        return;
    number = line + 5;
    name = strchr(number, ' ');
    if (name)
        *name++ = 0;
    if (!radio_on || !*number || find_state(CALL_INCOMING) || find_state(CALL_WAITING))
        return;
    add_call(find_state(CALL_ACTIVE) || find_state(CALL_HOLDING) ? CALL_WAITING : CALL_INCOMING, 1, number,
             name ? name : "");
    notify(UNSOL_CALL_STATE);
}

static void run_queue(void)
{
    char line[192];
    for (;;) {
        pthread_mutex_lock(&queue_lock);
        if (!queued) {
            pthread_mutex_unlock(&queue_lock);
            return;
        }
        memcpy(line, queue[0], sizeof(line));
        memmove(queue[0], queue[1], sizeof(queue[0]) * (size_t) --queued);
        pthread_mutex_unlock(&queue_lock);
        run_command(line);
    }
}

static void advance_outgoing(void)
{
    int i, changed = 0;
    for (i = 0; i < MAX_CALLS; i++) {
        if (!calls[i].used || (calls[i].state != CALL_DIALING && calls[i].state != CALL_ALERTING))
            continue;
        calls[i].age++;
        if (calls[i].state == CALL_DIALING && calls[i].age >= ALERT_TICKS) {
            calls[i].state = CALL_ALERTING;
            changed = 1;
        } else if (calls[i].state == CALL_ALERTING && config.answer_after
                   && calls[i].age >= config.answer_after * TICKS_PER_SECOND) {
            calls[i].state = CALL_ACTIVE;
            changed = 1;
        }
    }
    if (changed)
        notify(UNSOL_CALL_STATE);
}

static void greet(void)
{
    Parcel p = { .size = 0 };
    put_int(&p, 1);
    put_int(&p, UNSOL_CONNECTED);
    put_ints(&p, 1, 9, 0);
    send_frame(&p);
    announce_radio();
}

static void repeat_ring(void)
{
    static int age;
    if (!find_state(CALL_INCOMING)) {
        age = 0;
    } else if (++age >= RING_TICKS) {
        age = 0;
        notify(UNSOL_CALL_RING);
    }
}

static void serve(void)
{
    unsigned char buffer[8192];
    int used = 0;
    link_broken = 0;
    radio_on = 0;
    radio_wanted = 0;
    memset(calls, 0, sizeof(calls));
    load_config();
    greet();
    while (!link_broken) {
        int n = recv(phone, buffer + used, sizeof(buffer) - used, MSG_DONTWAIT);
        if (n == 0 || (n < 0 && errno != EAGAIN))
            break;
        if (n > 0)
            used += n;
        while (used >= 4) {
            int length = (buffer[0] << 24) | (buffer[1] << 16) | (buffer[2] << 8) | buffer[3];
            if (length < 0 || length > (int) sizeof(buffer) - 4)
                return;
            if (used < length + 4)
                break;
            handle_request(buffer + 4, length);
            used -= length + 4;
            memmove(buffer, buffer + length + 4, used);
        }
        run_queue();
        advance_outgoing();
        repeat_ring();
        usleep(TICK_US);
    }
}

static int listen_on(const char *name)
{
    struct sockaddr_un address;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    snprintf(address.sun_path, sizeof(address.sun_path), "/dev/socket/%s", name);
    if (fd < 0 || bind(fd, (struct sockaddr *) &address, sizeof(address)) || listen(fd, 4))
        exit(1);
    return fd;
}

static void *control_thread(void *argument)
{
    int server = (int) (intptr_t) argument;
    for (;;) {
        char line[192];
        int used = 0;
        int client = accept(server, NULL, NULL);
        if (client < 0) {
            usleep(TICK_US);
            continue;
        }
        while (used < (int) sizeof(line) - 1) {
            int n = recv(client, line + used, sizeof(line) - 1 - used, 0);
            if (n <= 0)
                break;
            used += n;
            if (memchr(line, '\n', used))
                break;
        }
        close(client);
        line[used] = 0;
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0])
            continue;
        pthread_mutex_lock(&queue_lock);
        if (queued < 8)
            memcpy(queue[queued++], line, sizeof(line));
        pthread_mutex_unlock(&queue_lock);
    }
}

int main(void)
{
    pthread_t thread;
    int modem = listen_on("rild");
    int control = listen_on("modemd");
    if (pthread_create(&thread, NULL, control_thread, (void *) (intptr_t) control))
        return 1;
    for (;;) {
        phone = accept(modem, NULL, NULL);
        if (phone < 0) {
            usleep(TICK_US);
            continue;
        }
        serve();
        close(phone);
        phone = -1;
    }
}
