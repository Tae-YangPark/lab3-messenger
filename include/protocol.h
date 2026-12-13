#ifndef MESSENGER_PROTOCOL_H
#define MESSENGER_PROTOCOL_H
#include <glib.h>

// Validate server responses before changing the UI or opening a file.
gboolean response_valid(char **fields);
#endif
