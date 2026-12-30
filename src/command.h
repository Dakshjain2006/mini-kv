#pragma once

#include <string>

class Store;

// Runs one text command, such as "SET name Asha", and returns the reply.
std::string run_command(Store& store, const std::string& line);
