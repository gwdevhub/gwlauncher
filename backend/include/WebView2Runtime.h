#pragma once

#include <string>

namespace gwl {

// Checks discovery before the windowing library can reduce every failure to a missing-runtime prompt.
void requireWebView2Runtime();

// Adds Windows error details and recovery advice to the windowing library's WebView2 failures.
std::string describeWebView2Failure(const std::string& message);

}  // namespace gwl
