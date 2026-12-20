#pragma once

// Handles a pending Tab press of the console line editor: completes the
// command name (first word) or a path (other words, relative to the working
// directory), or lists the candidates when several match. printPrompt
// redraws the prompt after a list.
void ShellCompleteTab(void (*print_prompt)());
