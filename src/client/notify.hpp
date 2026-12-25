#pragma once

#include <string>

namespace rpp::client {

// Best-effort Linux desktop notification through notify-send.  Does nothing
// when notify-send is not installed (headless servers, CI containers) or when
// the notification helper cannot be spawned.
void desktop_notify(const std::string& title, const std::string& body, bool critical);

}  // namespace rpp::client
