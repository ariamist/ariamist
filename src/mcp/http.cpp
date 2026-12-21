#include "mcp/wire.h"

#include <huxerui/http.h>
#include <algorithm>
#include <cctype>
#include <utility>

namespace ariamist::mcp {
namespace {
using namespace huxerui;
using Result = ariamist::mcp::Result;

std::string ContentType(const HttpResponse& response) {
  auto lower = [](std::string s) {
    for (auto& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
  };
  for (const auto& header : response.Headers())
    if (lower(header.name) == "content-type")
      return lower(header.value.substr(0, header.value.find_first_of("; ")));
  return {};
}

// SSE data lines may cross arbitrary network chunks. Only a blank line ends an event.
struct EventStream {
  Decoder decoder;
  std::string line;
  std::string data;
  bool first = true;
  bool cr = false;

  std::optional<Result> Feed(const Bytes& bytes) {
    for (auto byte : bytes) {
      char c = static_cast<char>(byte);
      if (std::exchange(cr, false) && c == '\n') continue;
      if (c != '\n' && c != '\r') {
        line += c;
        continue;
      }
      cr = c == '\r';
      if (std::exchange(first, false) && line.starts_with("\xef\xbb\xbf")) line.erase(0, 3);
      if (line.empty() && !data.empty()) {
        auto response = decoder.Frame(data);
        data.clear();
        if (response) return response;
      } else if (line.starts_with("data:") || line == "data") {
        auto value = std::string_view(line).substr(std::min<std::size_t>(5, line.size()));
        if (value.starts_with(' ')) value.remove_prefix(1);
        data += value;
        data += '\n';
      }
      line.clear();
    }
    return {};
  }
};

kit::Async<Reply> Post(HttpRequest request, std::string id) {
  HttpClient client;
  auto sent = co_await client.SendAsync(std::move(request));
  if (!sent.Succeeded()) {
    auto code = sent.Error().code == HttpErrorCode::Timeout ? Code::DeadlineExceeded : Code::ProviderFailure;
    co_return Result::Failure({code, "MCP connection failed."});
  }
  auto response = std::move(sent).Value();
  auto status = response.StatusCode();
  if (status == 401 || status == 403) co_return Result::Failure({Code::PermissionDenied, "MCP authorization failed."});
  if (status == 429) co_return Result::Failure({Code::RateLimited, "MCP rate limited."});
  if (status != 200) co_return Result::Failure({Code::ProviderFailure, "Unexpected MCP HTTP status."});
  auto type = ContentType(response);
  auto failure = [](IoErrorCode code) {
    return Result::Failure({code == IoErrorCode::Timeout ? Code::DeadlineExceeded : Code::ProtocolError,
                            "Incomplete MCP response."});
  };
  if (type == "application/json") {
    auto body = co_await response.ReadStringAsync();
    if (!body.Succeeded()) co_return failure(body.Error().code);
    auto frame = Decoder{std::move(id)}.Frame(body.Value());
    if (frame) co_return std::move(*frame);
  } else if (type == "text/event-stream") {
    EventStream stream{{std::move(id)}};
    while (true) {
      auto bytes = co_await response.Body().ReadAsync(16384);
      if (!bytes.Succeeded()) co_return failure(bytes.Error().code);
      if (bytes->empty()) break;
      if (auto frame = stream.Feed(bytes.Value())) co_return std::move(*frame);
    }
  }
  co_return Result::Failure({Code::ProtocolError, "Missing MCP response."});
}

Task<void> Dispatch(HttpRequest request, std::string id, CallbackCompletion<Result> done) {
  try {
    auto result = co_await Post(std::move(request), std::move(id));
    done.Complete(std::move(result));
  } catch (const std::invalid_argument&) {
    done.Complete(Result::Failure({Code::InvalidArgument, "Invalid MCP address."}));
  } catch (...) {
    done.Complete(Result::Failure({Code::ProviderFailure, "MCP connection failed."}));
  }
}

class HttpChannel final : public Channel {
public:
  explicit HttpChannel(McpEndpoint endpoint) : endpoint_(std::move(endpoint)) {}

  kit::Async<Reply> Send(Request input, std::stop_token stop) override {
    HttpRequest request{
        .url = endpoint_.address,
        .method = HttpMethod::Post,
        .headers = {{"Accept", "application/json, text/event-stream"}, {"Content-Type", "application/json"},
                    {"MCP-Protocol-Version", std::string(kit::McpToolProtocolVersion)}, {"Mcp-Method", input.method}},
        .body = HttpBody(input.body), .timeout = endpoint_.timeout, .max_response_bytes = max_bytes,
        .redirect_policy = HttpRedirectPolicy::Manual,
    };
    if (!input.name.empty()) request.headers.push_back({"Mcp-Name", input.name});
    if (!endpoint_.bearer.empty()) request.headers.push_back({"Authorization", "Bearer " + endpoint_.bearer});
    auto start = [request = std::move(request), id = std::move(input.id), stop](CallbackCompletion<Result> done) mutable {
      auto task = UseApplicationTaskScope().Launch(Dispatch(std::move(request), std::move(id), done));
      auto cancel = [task, done] {
        task.Cancel();
        done.Complete(Result::Failure({Code::AlreadyClosed, "MCP exchange cancelled."}));
      };
      auto subscription = std::make_shared<std::stop_callback<decltype(cancel)>>(stop, cancel);
      return [task, subscription] { task.Cancel(); };
    };
    co_return co_await AwaitCallback<Result>(std::move(start));
  }

  Task<void> Close() override {
    endpoint_.bearer.clear();
    co_return;
  }
private:
  McpEndpoint endpoint_;
};
} // namespace

std::shared_ptr<Channel> Http(McpEndpoint endpoint) {
  return std::make_shared<HttpChannel>(std::move(endpoint));
}
} // namespace ariamist::mcp
