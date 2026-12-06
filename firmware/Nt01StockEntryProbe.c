/* Linux entry proof: change a single explicitly supplied FDT boot token. */
#include <stddef.h>
#include <stdint.h>

#define FDT_MAGIC 0xd00dfeedU
#define FDT_BEGIN_NODE 1U
#define FDT_END_NODE 2U
#define FDT_PROP 3U
#define FDT_NOP 4U
#define FDT_END 9U

static uint32_t Be32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 |
           (uint32_t)bytes[2] << 8 | bytes[3];
}

static size_t StringSize(const uint8_t *data, size_t available)
{
    for (size_t index = 0; index < available; ++index)
        if (!data[index])
            return index + 1;
    return 0;
}

static int Equal(const uint8_t *left, const char *right, size_t length)
{
    for (size_t index = 0; index < length; ++index)
        if (left[index] != (uint8_t)right[index])
            return 0;
    return 1;
}

static int Delimiter(uint8_t value)
{
    return value == ' ' || value == '\t';
}

static uint8_t *FindToken(uint8_t *args, size_t length)
{
#ifdef NT01_HANDOFF_TELEMETRY
    static const char pending[] = "nt01_handoff=0000000000000000,0000000000000000,00,0000000000000000";
    static const char key[] = "nt01_handoff=";
#elif defined(NT01_WATCHDOG_STATUS)
    static const char pending[] = "nt01_wdt=p,00000000,00000000,00000000";
    static const char key[] = "nt01_wdt=";
#else
    static const char pending[] = "nt01_entry=pending";
    static const char key[] = "nt01_entry=";
#endif
    uint8_t *result = NULL;

    if (!length || StringSize(args, length) != length)
        return NULL;
    size_t index = 0;
    while (index + 1 < length) {
        size_t begin = index;
        while (args[index] && !Delimiter(args[index]))
            ++index;
        size_t token_size = index - begin;
        if (token_size >= sizeof(key) - 1 && Equal(args + begin, key, sizeof(key) - 1)) {
            if (result || token_size != sizeof(pending) - 1 ||
                !Equal(args + begin, pending, token_size))
                return NULL;
            result = args + begin + sizeof(key) - 1;
        }
        if (args[index])
            ++index;
    }
    return result;
}

#if defined(NT01_HANDOFF_TELEMETRY) || defined(NT01_WATCHDOG_STATUS)
static void Hex(uint8_t *destination, unsigned count, uint64_t value)
{
    static const char digits[] = "0123456789abcdef";
    for (unsigned index = 0; index < count; ++index)
        destination[index] = (uint8_t)digits[(value >> (4 * (count - index - 1))) & 15];
}

#endif

#ifdef NT01_WATCHDOG_STATUS
/* Only Qualcomm's read-only Gunyah watchdog STATUS operation is linked. */
extern void Nt01ReadWatchdogStatus(uint32_t values[3]);

static int ExactString(const uint8_t *data, uint32_t length, const char *value, size_t size)
{
    return length == size && Equal(data, value, size);
}

int Nt01MarkDirectEntry(uint8_t *dtb)
{
#elif defined(NT01_HANDOFF_TELEMETRY)
int Nt01MarkDirectEntry(uint8_t *dtb, uintptr_t image_base, uint64_t current_el, uint64_t sctlr)
{
#else
int Nt01MarkDirectEntry(uint8_t *dtb)
{
    static const char entered[] = "entered";
#endif
    if (!dtb || ((uintptr_t)dtb & 7) || Be32(dtb) != FDT_MAGIC)
        return 0;
    uint32_t bytes = Be32(dtb + 4);
    if (bytes < 40 || bytes > 2 * 1024 * 1024 || Be32(dtb + 20) != 17)
        return 0;
    uint32_t cursor = Be32(dtb + 8);
    uint32_t strings = Be32(dtb + 12);
    uint32_t strings_size = Be32(dtb + 32);
    uint32_t struct_size = Be32(dtb + 36);
    if (cursor < 40 || (cursor & 3) || cursor > bytes || struct_size > bytes - cursor ||
        strings < cursor + struct_size || strings > bytes || strings_size > bytes - strings)
        return 0;

    uint32_t end = cursor + struct_size;
    uint32_t depth = 0;
    uint8_t *mark = NULL;
    int root_seen = 0;
    int chosen = 0;
    int saw_bootargs = 0;
#ifdef NT01_WATCHDOG_STATUS
    int hypervisor = 0;
    int watchdog = 0;
    unsigned watchdog_nodes = 0;
    unsigned watchdog_properties = 0;
#endif
    while (end - cursor >= 4) {
        uint32_t tag = Be32(dtb + cursor);
        cursor += 4;
        if (tag == FDT_BEGIN_NODE) {
            size_t length = StringSize(dtb + cursor, end - cursor);
            if (!length || ((length + 3) & ~3U) > end - cursor)
                return 0;
            if (depth == 0) {
                if (root_seen || length != 1)
                    return 0;
                root_seen = 1;
            }
            ++depth;
            if (depth == 2)
                chosen = length == sizeof("chosen") && Equal(dtb + cursor, "chosen", length);
#ifdef NT01_WATCHDOG_STATUS
            static const char parent[] = "hypervisor";
            static const char child[] = "qcom,gh-watchdog";
            if (depth == 2)
                hypervisor = ExactString(dtb + cursor, length, parent, sizeof(parent));
            if (depth == 3) {
                watchdog = hypervisor && ExactString(dtb + cursor, length, child, sizeof(child));
                if (watchdog && ++watchdog_nodes != 1)
                    return 0;
            }
#endif
            cursor += (length + 3) & ~3U;
        } else if (tag == FDT_END_NODE) {
            if (!depth)
                return 0;
#ifdef NT01_WATCHDOG_STATUS
            if (depth == 3)
                watchdog = 0;
            if (depth == 2)
                hypervisor = 0;
#endif
            if (depth-- == 2)
                chosen = 0;
        } else if (tag == FDT_PROP) {
            if (end - cursor < 8 || !depth)
                return 0;
            uint32_t length = Be32(dtb + cursor);
            uint32_t name = Be32(dtb + cursor + 4);
            cursor += 8;
            if (length > end - cursor || ((length + 3) & ~3U) > end - cursor || name >= strings_size)
                return 0;
            uint8_t *name_string = dtb + strings + name;
            if (!StringSize(name_string, strings_size - name))
                return 0;
            if (chosen && depth == 2 && strings_size - name >= sizeof("bootargs") &&
                Equal(name_string, "bootargs", sizeof("bootargs"))) {
                if (saw_bootargs)
                    return 0;
                saw_bootargs = 1;
                mark = FindToken(dtb + cursor, length);
            }
#ifdef NT01_WATCHDOG_STATUS
            if (watchdog && depth == 3) {
                static const char compatible[] = "compatible";
                static const char status[] = "status";
                static const char binding[] = "qcom,gh-watchdog";
                size_t name_length = StringSize(name_string, strings_size - name);
                if (ExactString(name_string, name_length, compatible, sizeof(compatible))) {
                    if ((watchdog_properties & 1) ||
                        !ExactString(dtb + cursor, length, binding, sizeof(binding)))
                        return 0;
                    watchdog_properties |= 1;
                }
                if (ExactString(name_string, name_length, status, sizeof(status))) {
                    if ((watchdog_properties & 2) ||
                        (!ExactString(dtb + cursor, length, "okay", sizeof("okay")) &&
                         !ExactString(dtb + cursor, length, "ok", sizeof("ok"))))
                        return 0;
                    watchdog_properties |= 2;
                }
            }
#endif
            cursor += (length + 3) & ~3U;
        } else if (tag == FDT_END) {
            if (!root_seen || depth || cursor != end || !mark)
                return 0;
#ifdef NT01_WATCHDOG_STATUS
            if (watchdog_nodes != 1 || !(watchdog_properties & 1))
                return 0;
            uint32_t status[3];
            Nt01ReadWatchdogStatus(status);
            mark[0] = 's';
            Hex(mark + 2, 8, status[0]);
            Hex(mark + 11, 8, status[0] == 0 ? status[1] : 0);
            Hex(mark + 20, 8, status[0] == 0 ? status[2] : 0);
#elif defined(NT01_HANDOFF_TELEMETRY)
            if (current_el != 4 && current_el != 8)
                return 0;
            Hex(mark, 16, image_base);
            Hex(mark + 17, 16, (uintptr_t)dtb);
            Hex(mark + 34, 2, current_el >> 2);
            Hex(mark + 37, 16, sctlr);
#else
            for (size_t index = 0; index < sizeof(entered) - 1; ++index)
                mark[index] = (uint8_t)entered[index];
#endif
            return 1;
        } else if (tag != FDT_NOP) {
            return 0;
        }
    }
    return 0;
}
