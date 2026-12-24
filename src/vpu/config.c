// SPDX-License-Identifier: GPL-2.0-only
#include "config.h"
#include "hw.h"

#define MOST_OPTIONS    256u
#define MOST_TEXT       12288u
#define LINE_LENGTH     98u                 /* the rest of a longer one is ignored */
#define MOST_INCLUDES   4u                  /* one inside another */

static struct option {
    const char *name, *value;
    bool used;
} options[MOST_OPTIONS];
static uint32_t option_count;
static char kept[MOST_TEXT];                /* their names and values */
static uint32_t kept_length;

static const struct config_board *board;

/* Different kinds of filter all have to match. One of the same kind replaces the last. */
enum filter { MODEL, NONE, VARIABLE, TRYBOOT, SCREEN, SERIAL, PIN, PORT, FILTERS };
static bool matches[FILTERS];

static char lower(char c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; }
static bool is_space(char c) { return c == ' ' || c == '\t'; }

static bool same(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

/* If the text starts with this, in capitals or not, what comes after it. */
static const char *after(const char *text, const char *start)
{
    for (; *start; text++, start++)
        if (lower(*text) != lower(*start))
            return 0;
    return text;
}

static bool same_any_case(const char *a, const char *b)
{
    const char *rest = after(a, b);
    return rest && !*rest;
}

bool config_parse_number(const char **text, int32_t *number)
{
    const char *p = *text;
    bool negative = *p == '-';
    if (negative)
        p++;
    uint32_t base = 10, v = 0, digits = 0;
    if (p[0] == '0' && lower(p[1]) == 'x') {
        base = 16;
        p += 2;
    }
    for (;; p++, digits++) {
        char c = lower(*p);
        uint32_t d = c >= '0' && c <= '9' ? (uint32_t)(c - '0') :
                     c >= 'a' && c <= 'f' ? (uint32_t)(c - 'a') + 10 : 16;
        if (d >= base)
            break;
        v = v * base + d;
    }
    if (!digits)
        return false;
    *text = p;
    *number = (int32_t)(negative ? -v : v);
    return true;
}

/* All of the text is one number. */
static bool whole_number(const char *text, uint32_t *number)
{
    int32_t n;
    if (!config_parse_number(&text, &n) || *text)
        return false;
    *number = (uint32_t)n;
    return true;
}

/* --- filters --- */

/* The value of a boot variable. Ones that only later models have are 0. */
static bool variable(const char **text, uint32_t *value)
{
    static const char *const others[] = { "boot_arg1", "bootvar0", "boot_count" };
    const char *rest;
    if ((rest = after(*text, "cust_otp")) && *rest >= '0' && *rest <= '7') {
        *value = board->customer_otp((uint32_t)(*rest++ - '0'));
    } else if ((rest = after(*text, "boot_partition"))) {
        *value = board->boot_partition;
    } else if ((rest = after(*text, "partition"))) {
        *value = board->partition;
    } else {
        for (uint32_t i = 0; i < sizeof others / sizeof *others && !rest; i++)
            rest = after(*text, others[i]);
        *value = 0;
    }
    if (!rest)
        return false;
    *text = rest;
    return true;
}

/* Such as "partition=2" or "cust_otp0&0x3=1". False if it isn't one. */
static bool expression(const char *text, bool *result)
{
    uint32_t v;
    int32_t n;
    if (!variable(&text, &v))
        return false;
    char op = *text++;
    if ((op != '=' && op != '&' && op != '<' && op != '>') || !config_parse_number(&text, &n))
        return false;
    if (op == '&' && *text == '=') {
        text++;
        v &= (uint32_t)n;
        op = '=';
        if (!config_parse_number(&text, &n))
            return false;
    }
    if (*text)
        return false;
    uint32_t c = (uint32_t)n;
    *result = op == '=' ? v == c : op == '&' ? (v & c) != 0 : op == '<' ? v < c : v > c;
    return true;
}

static bool pin_filter(const char *text, bool *result)
{
    int32_t pin, level;
    if (!(text = after(text, "gpio")) || !config_parse_number(&text, &pin) || *text++ != '=' ||
        !config_parse_number(&text, &level) || *text || pin < 0 || pin > 53)
        return false;
    *result = board->pin((uint32_t)pin) == (level != 0);
    return true;
}

static void filter(const char *text)
{
    const char *rest;
    uint32_t n;
    bool result;
    if (same_any_case(text, "all")) {
        for (uint32_t i = 0; i < FILTERS; i++)
            matches[i] = true;
    } else if (same_any_case(text, "none")) {
        matches[NONE] = false;
    } else if (same_any_case(text, "tryboot")) {
        matches[TRYBOOT] = false;               /* not something that we do yet */
    } else if (same_any_case(text, "pi0")) {
        matches[MODEL] = true;
    } else if ((rest = after(text, "board-type="))) {
        matches[MODEL] = whole_number(rest, &n) && n == board->type;
    } else if ((rest = after(text, "edid="))) {
        matches[SCREEN] = same_any_case(rest, board->screen_name());
    } else if ((rest = after(text, "hdmi:"))) {
        matches[PORT] = whole_number(rest, &n) && n == 0;
    } else if (after(text, "0x") && whole_number(text, &n)) {
        matches[SERIAL] = n == board->serial;
    } else if (pin_filter(text, &result)) {
        matches[PIN] = result;
    } else if (expression(text, &result)) {
        matches[VARIABLE] = result;
    } else {
        if (!after(text, "pi") && !after(text, "cm"))
            fw_log("config: [%s] isn't a filter we know\n", text);
        matches[MODEL] = false;                 /* another model, perhaps a future one */
    }
}

/* --- lines --- */

static const char *keep(const char *text)
{
    uint32_t start = kept_length;
    do {
        if (kept_length == MOST_TEXT)
            return 0;
        kept[kept_length++] = *text;
    } while (*text++);
    return kept + start;
}

static void add(const char *name, const char *value)
{
    uint32_t before = kept_length;
    const char *n = keep(name), *v = n ? keep(value) : 0;
    if (!v || option_count == MOST_OPTIONS) {
        kept_length = before;
        fw_log("config: too much; no room for %s\n", name);
        return;
    }
    options[option_count++] = (struct option){ n, v, false };
}

static void parse(const char *text, uint32_t length, uint32_t depth);

static void line(char *text, uint32_t depth)
{
    while (is_space(*text))
        text++;
    /* Leave out a comment: a whole line, or after a space. */
    uint32_t end = 0;
    for (uint32_t i = 0; text[i] && !(text[i] == '#' && (!i || is_space(text[i - 1]))); i++)
        if (!is_space(text[i]))
            end = i + 1;
    text[end] = 0;
    if (!end)
        return;

    if (*text == '[') {
        if (text[end - 1] == ']') {
            text[end - 1] = 0;
            filter(text + 1);
        }
        return;
    }
    for (uint32_t i = 0; i < FILTERS; i++)
        if (!matches[i])
            return;

    char *rest = (char *)after(text, "include");
    if (rest && is_space(*rest)) {
        while (is_space(*rest))
            rest++;
        uint32_t length;
        const char *included = depth < MOST_INCLUDES ? board->file(rest, &length) : 0;
        if (included)
            parse(included, length, depth + 1);
        else
            fw_log("config: can't include %s\n", rest);
        return;
    }

    /* "name=value", or "initramfs file address". */
    char *value = text;
    while (*value && *value != '=' && !is_space(*value))
        value++;
    char *name_end = value;
    while (is_space(*value))
        value++;
    if (*value == '=')
        value++;
    while (is_space(*value))
        value++;
    *name_end = 0;
    /* The first HDMI port, which is the only one here. */
    if (name_end - text > 2 && name_end[-2] == ':' && name_end[-1] == '0')
        name_end[-2] = 0;
    add(text, value);
}

static void parse(const char *text, uint32_t length, uint32_t depth)
{
    for (uint32_t at = 0; at < length && text[at]; at++) {
        char copy[LINE_LENGTH + 1];
        uint32_t n = 0;
        for (; at < length && text[at] && text[at] != '\n'; at++)
            if (n < LINE_LENGTH && text[at] != '\r')
                copy[n++] = text[at];
        copy[n] = 0;
        line(copy, depth);
        if (at < length && !text[at])
            break;
    }
}

void config_parse(const char *text, uint32_t length, const struct config_board *b)
{
    board = b;
    option_count = kept_length = 0;
    filter("all");
    parse(text, length, 0);
}

/* --- answers --- */

const char *config_each(const char *name, uint32_t *at)
{
    while (*at < option_count) {
        struct option *o = &options[(*at)++];
        if (same(o->name, name)) {
            o->used = true;
            return o->value;
        }
    }
    return 0;
}

const char *config_text(const char *name)
{
    const char *value = 0, *v;
    for (uint32_t at = 0; (v = config_each(name, &at)); )
        value = v;
    return value;
}

int32_t config_number(const char *name, int32_t otherwise)
{
    const char *value = config_text(name);
    int32_t n;
    return value && config_parse_number(&value, &n) ? n : otherwise;
}

void config_log_unused(void)
{
    for (uint32_t i = 0; i < option_count; i++)
        if (!options[i].used)
            fw_log("config: %s=%s has no effect here\n", options[i].name, options[i].value);
}
