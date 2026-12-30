// The USB console's commands (docs/SCAN_ENGINE.md, "USB console").
#ifndef C5MK_CONSOLE_H
#define C5MK_CONSOLE_H

namespace console {

// Runs one command line (modified in place).
void run(char* line);
void printStatus();

}  // namespace console

#endif
