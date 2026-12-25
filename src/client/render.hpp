#pragma once

#include <cstdint>
#include <ostream>
#include <string>
#include <vector>

#include "web/json.hpp"

namespace rpp::client {

std::string human_bytes(std::uint64_t bytes);
std::string target_string(const web::Json& target);
std::string status_label(const std::string& status);
std::string set_status_label(const std::string& status);
std::string job_state_label(const std::string& state);
std::string job_kind_label(const std::string& kind);

void print_info(const web::Json& info, std::ostream& out);
void print_repos(const web::Json& repos, std::ostream& out);
void print_packages(const web::Json& packages, std::ostream& out);
void print_uploads(const web::Json& uploads, std::ostream& out);
void print_upload_detail(const web::Json& upload, std::ostream& out);
void print_upload_fix(const web::Json& result, std::ostream& out);
void print_preview(const web::Json& preview, bool show_unchanged, std::ostream& out);
void print_job(const web::Json& job, bool show_log, std::ostream& out);
void print_sync_jobs(const web::Json& jobs, std::ostream& out);
void print_sync_job(const web::Json& job, std::ostream& out);
void print_override_result(const web::Json& result, std::ostream& out);

}  // namespace rpp::client
