// The small library every erode program is linked with.
// Strings and arrays are plain pointers, NULL means the value was moved away.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void fail(const char* message) {
    fflush(stdout);
    fprintf(stderr, "Runtime error: %s\n", message);
    exit(1);
}

void* erode_alloc(int size) {
    void* memory = malloc(size > 0 ? size : 1);
    if (!memory)
        fail("out of memory");
    return memory;
}

void erode_free(void* memory) {
    free(memory);
}

// Printing

void erode_print_int(int value) { printf("%d", value); }
void erode_print_float(float value) { printf("%g", value); }
void erode_print_bool(int value) { printf("%s", value ? "true" : "false"); }
void erode_print_char(int value) { printf("%c", value); }
void erode_print_string(const char* value) { printf("%s", value); }
void erode_print_newline(void) { printf("\n"); }

// Strings

char* erode_string_new(const char* text) {
    char* copy = erode_alloc(strlen(text) + 1);
    strcpy(copy, text);
    return copy;
}

char* erode_string_concat(const char* left, const char* right) {
    char* result = erode_alloc(strlen(left) + strlen(right) + 1);
    strcpy(result, left);
    strcat(result, right);
    return result;
}

int erode_string_compare(const char* left, const char* right) {
    return strcmp(left, right);
}

int erode_string_len(const char* text) {
    return strlen(text);
}

int erode_string_at(const char* text, int index) {
    if (index < 0 || index >= (int)strlen(text))
        fail("string index out of bounds");
    return text[index];
}

void erode_string_drop(char* text) {
    free(text);
}

char* erode_input(void) {
    int size = 64;
    int length = 0;
    char* line = erode_alloc(size);
    int c;
    while ((c = getchar()) != EOF && c != '\n') {
        if (length + 1 == size) {
            size *= 2;
            line = realloc(line, size);
            if (!line)
                fail("out of memory");
        }
        line[length++] = c;
    }
    line[length] = '\0';
    return line;
}

// Conversions

char* erode_int_to_string(int value) {
    char buffer[32];
    snprintf(buffer, sizeof(buffer), "%d", value);
    return erode_string_new(buffer);
}

char* erode_float_to_string(float value) {
    char buffer[64];
    snprintf(buffer, sizeof(buffer), "%g", value);
    return erode_string_new(buffer);
}

char* erode_bool_to_string(int value) {
    return erode_string_new(value ? "true" : "false");
}

char* erode_char_to_string(int value) {
    char buffer[2] = {(char)value, '\0'};
    return erode_string_new(buffer);
}

int erode_string_to_int(const char* text) { return strtol(text, NULL, 10); }
float erode_string_to_float(const char* text) { return strtof(text, NULL); }

// Arrays, the header sits right before the elements

typedef struct {
    long length;
    long capacity;
} ArrayHeader;

static ArrayHeader* header_of(void* array) {
    return (ArrayHeader*)array - 1;
}

void* erode_array_new(int length, int elementSize) {
    ArrayHeader* header = erode_alloc(sizeof(ArrayHeader) + length * elementSize);
    header->length = length;
    header->capacity = length;
    return header + 1;
}

int erode_array_len(void* array) {
    return header_of(array)->length;
}

void erode_array_check(void* array, int index) {
    if (index < 0 || index >= header_of(array)->length)
        fail("array index out of bounds");
}

// Makes room for one more element, the array may move while doing that
void* erode_array_grow(void* array, int elementSize) {
    ArrayHeader* header = header_of(array);
    if (header->length == header->capacity) {
        header->capacity = header->capacity ? header->capacity * 2 : 4;
        header = realloc(header, sizeof(ArrayHeader) + header->capacity * elementSize);
        if (!header)
            fail("out of memory");
    }
    header->length++;
    return header + 1;
}

// Returns the index of the removed element
int erode_array_shrink(void* array) {
    ArrayHeader* header = header_of(array);
    if (header->length == 0)
        fail("pop from an empty array");
    header->length--;
    return header->length;
}

void* erode_array_clone(void* array, int elementSize) {
    int length = header_of(array)->length;
    void* copy = erode_array_new(length, elementSize);
    memcpy(copy, array, (size_t)length * elementSize);
    return copy;
}

void erode_array_drop(void* array) {
    if (array)
        free(header_of(array));
}

// Threads

typedef struct {
    pthread_t id;
    int (*function)(void*);
    void* arguments;
    int result;
} Thread;

static void* run_thread(void* data) {
    Thread* thread = data;
    thread->result = thread->function(thread->arguments);
    return NULL;
}

void* erode_thread_spawn(int (*function)(void*), void* arguments) {
    Thread* thread = erode_alloc(sizeof(Thread));
    thread->function = function;
    thread->arguments = arguments;
    thread->result = 0;
    if (pthread_create(&thread->id, NULL, run_thread, thread) != 0)
        fail("could not start thread");
    return thread;
}

int erode_thread_join(void* handle) {
    Thread* thread = handle;
    pthread_join(thread->id, NULL);
    int result = thread->result;
    free(thread);
    return result;
}

// A thread nobody joined is still waited for before its handle goes away
void erode_thread_drop(void* handle) {
    if (handle)
        erode_thread_join(handle);
}
