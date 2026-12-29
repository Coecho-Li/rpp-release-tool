#include "client/messages.hpp"

#include "i18n.hpp"

namespace rpp::client {

std::string ctr_lang(std::string_view key, bool zh) {
  return rpp::tr_lang(key, zh ? rpp::Lang::ZhCN : rpp::Lang::EnUS);
}

std::string ctr(std::string_view key) {
  return rpp::tr(key);
}

}  // namespace rpp::client
