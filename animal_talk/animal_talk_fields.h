#ifndef LED_CONTROLLER_ANIMAL_TALK_FIELDS_H
#define LED_CONTROLLER_ANIMAL_TALK_FIELDS_H

#include <string.h>

#define ANIMAL_TALK_FIELD_SPACE " \t\r\n\v\f"

static inline const char* skip_field_space(const char* text)
{
    return text + strspn(text, ANIMAL_TALK_FIELD_SPACE);
}

static inline int read_comma_field(const char** fields, char* field, size_t size)
{
    if (!*fields)
        return 0;

    const char* start = skip_field_space(*fields);
    size_t length = strcspn(start, ",");
    const char* separator = start + length;
    while (length && strchr(ANIMAL_TALK_FIELD_SPACE, start[length - 1]))
        --length;

    if (!length || length >= size)
        return 0;
    memcpy(field, start, length);
    field[length] = '\0';
    *fields = *separator ? separator + 1 : NULL;
    return 1;
}

static inline int resolve_wav_path(const char* ini_path, char* wav, size_t size)
{
    if (wav[0] == '/')
        return 1;

    const char* separator = strrchr(ini_path, '/');
#ifdef _WIN32
    if (wav[0] == '\\' || (wav[0] && wav[1] == ':'))
        return 1;
    const char* backslash = strrchr(ini_path, '\\');
    if (backslash && (!separator || backslash > separator))
        separator = backslash;
#endif
    size_t prefix = separator ? (size_t)(separator - ini_path) + 1 : 0;
    size_t length = strlen(wav);
    if (prefix + length >= size)
        return 0;
    memmove(wav + prefix, wav, length + 1);
    memcpy(wav, ini_path, prefix);
    return 1;
}

#endif
