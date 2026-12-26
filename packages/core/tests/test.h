// A test case returns an empty string, or what went wrong.
#pragma once
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

struct TestCase { const char *name; std::function<std::string()> run; };
std::vector<TestCase> &tests();
struct Register { Register(const char *name, std::function<std::string()> run) { tests().push_back({name, std::move(run)}); } };

inline std::string failed(const char *what, double value) { char text[200]; std::snprintf(text, sizeof text, "%s (%.6g)", what, value); return text; }
#define TEST(name) static std::string name(); static Register register_##name(#name, name); static std::string name()
#define CHECK(condition, value) do { if (!(condition)) return failed(#condition, double(value)); } while (0)
