#pragma once

#include "web/internal.hpp"

namespace rpp {

// Versioned JSON API served by the optional --web process.
Resp handle_api(Server& s, Req& req, Lang lang);

}  // namespace rpp
