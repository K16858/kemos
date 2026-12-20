#pragma once

// Task context only. Both return only on failure, with the error message.
const char* AcpiReboot();
const char* AcpiShutdown();
