#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <set>

#include "simdjson.h"
#include "gtest/gtest.h"
#include "ada.h"
#include "ada/url_components.h"

using namespace simdjson;

#ifndef WPT_DATA_DIR
#define WPT_DATA_DIR "wpt/"
#endif
const char* URLTESTDATA_JSON = WPT_DATA_DIR "urltestdata.json";

// This function copies your input onto a memory buffer that
// has just the necessary size. This will entice tools to detect
// an out-of-bound access.
ada::result<ada::url> ada_parse(std::string_view view,
                                const ada::url* base = nullptr) {
  std::cout << "about to parse '" << view << "' [" << view.size() << " bytes]"
            << std::endl;
  std::unique_ptr<char[]> buffer(new char[view.size()]);
  memcpy(buffer.get(), view.data(), view.size());
  return ada::parse(std::string_view(buffer.get(), view.size()), base);
}

bool file_exists(const char* filename) {
  namespace fs = std::filesystem;
  std::filesystem::path f{filename};
  if (std::filesystem::exists(filename)) {
    std::cout << "  file found: " << filename << std::endl;
    return true;
  } else {
    std::cout << "  file missing: " << filename << std::endl;
    return false;
  }
}

TEST(url_components, urltestdata_encoding) {
  ondemand::parser parser;
  size_t counter{};
  ASSERT_TRUE(file_exists(URLTESTDATA_JSON));
  padded_string json = padded_string::load(URLTESTDATA_JSON);
  ondemand::document doc = parser.iterate(json);
  for (auto element : doc.get_array()) {
    if (element.type() == ondemand::json_type::string) {
      std::string_view comment = element.get_string().value();
      std::cout << comment << std::endl;
    } else if (element.type() == ondemand::json_type::object) {
      ondemand::object object = element.get_object();
      std::string element_string =
          std::string(std::string_view(object.raw_json()));
      object.reset();

      auto input_element = object["input"];
      std::string_view input{};
      bool allow_replacement_characters = true;
      ASSERT_FALSE(
          input_element.get_string(allow_replacement_characters).get(input));
      std::cout << "input='" << input << "' [" << input.size() << " bytes]"
                << std::endl;
      std::string_view base;
      ada::result<ada::url> base_url;
      if (!object["base"].get(base)) {
        std::cout << "base=" << base << std::endl;
        base_url = ada_parse(base);
        if (!base_url) {
          bool failure = false;
          if (!object["failure"].get(failure) && failure == true) {
            // We are good. Failure was expected.
            continue;  // We can't proceed any further.
          } else {
            ASSERT_TRUE(base_url.has_value());
          }
        }
      }
      bool failure = false;
      ada::result<ada::url> input_url = (!object["base"].get(base))
                                            ? ada_parse(input, &*base_url)
                                            : ada_parse(input);

      if (object["failure"].get(failure)) {
        auto url = input_url.value();
        auto out = url.get_components();
        auto href = url.get_href();

        ASSERT_EQ(href.substr(0, out.protocol_end), url.get_protocol());

        if (!url.username.empty()) {
          size_t username_start = href.find(url.username);
          ASSERT_EQ(href.substr(username_start, url.username.size()),
                    url.get_username());
        }

        if (!url.password.empty()) {
          size_t password_start = out.username_end + 1;
          ASSERT_EQ(href.substr(password_start, url.password.size()),
                    url.get_password());
        }

        size_t host_start = out.host_start;
        if (url.has_credentials()) {
          ASSERT_EQ(url.get_href()[out.host_start], '@');
          host_start++;
        }
        ASSERT_EQ(href.substr(host_start, url.get_hostname().size()),
                  url.get_hostname());

        // host_end is an exclusive offset, so it must delimit the host on its
        // own without the caller consulting get_hostname().
        ASSERT_GE(out.host_end, host_start);
        ASSERT_EQ(href.substr(host_start, out.host_end - host_start),
                  url.get_hostname());

        if (url.port.has_value()) {
          ASSERT_EQ(out.port, url.port.value());
        } else {
          ASSERT_EQ(out.port, ada::url_components::omitted);
        }

        if (!url.get_pathname().empty()) {
          size_t pathname_end = std::string::npos;
          if (out.search_start != ada::url_components::omitted) {
            pathname_end = out.search_start;
          } else if (out.hash_start != ada::url_components::omitted) {
            pathname_end = out.hash_start;
          }
          ASSERT_EQ(href.substr(out.pathname_start,
                                pathname_end - out.pathname_start),
                    url.get_pathname());
        }

        if (!url.get_search().empty()) {
          ASSERT_EQ(href.substr(out.search_start, url.get_search().size()),
                    url.get_search());
        }

        if (!url.get_hash().empty()) {
          ASSERT_EQ(href.substr(out.hash_start, url.get_hash().size()),
                    url.get_hash());
        }
      }
    }
  }
  std::cout << "Tests executed = " << counter << std::endl;
  SUCCEED();
}

// ada::url and ada::url_aggregator must report the same offsets for the same
// input. url::get_components() used to return host_end one byte short, which
// made the offset pair unusable for slicing and, for an empty host, put
// host_end before host_start.
TEST(url_components, host_end_agrees_with_aggregator) {
  for (std::string_view input :
       {"https://example.com/foo", "https://example.com:1234/foo",
        "https://user@example.com/foo", "https://user:pass@example.com/foo",
        "https://user:pass@example.com:1234/foo", "file:///x",
        "https://example.com/foo?q=1#f", "ws://a/", "ftp://a.b.c/d"}) {
    auto url = ada::parse<ada::url>(input);
    auto aggregator = ada::parse<ada::url_aggregator>(input);
    ASSERT_TRUE(url) << input;
    ASSERT_TRUE(aggregator) << input;

    const auto from_url = url->get_components();
    const auto& from_aggregator = aggregator->get_components();
    ASSERT_EQ(from_url.host_start, from_aggregator.host_start) << input;
    ASSERT_EQ(from_url.host_end, from_aggregator.host_end) << input;
    ASSERT_EQ(from_url.pathname_start, from_aggregator.pathname_start) << input;

    const std::string href(aggregator->get_href());
    size_t host_start = from_url.host_start;
    if (url->has_credentials()) {
      host_start++;
    }
    ASSERT_GE(from_url.host_end, host_start) << input;
    ASSERT_EQ(href.substr(host_start, from_url.host_end - host_start),
              url->get_hostname())
        << input;
  }
  SUCCEED();
}

// A host-less URL left username_end at zero while protocol_end moved forward,
// so the offsets were no longer ascending and the library's own validator
// rejected them.
TEST(url_components, host_less_offsets_are_consistent) {
  for (std::string_view input :
       {"mailto:", "mailto:someone@example.com", "nx:65535",
        "data:text/plain,hello", "javascript:void(0)", "foo:/bar"}) {
    auto url = ada::parse<ada::url>(input);
    auto aggregator = ada::parse<ada::url_aggregator>(input);
    ASSERT_TRUE(url) << input;
    ASSERT_TRUE(aggregator) << input;

    const auto from_url = url->get_components();
    const auto& from_aggregator = aggregator->get_components();
    ASSERT_TRUE(from_url.check_offset_consistency()) << input;
    ASSERT_EQ(from_url.username_end, from_aggregator.username_end) << input;
    ASSERT_EQ(from_url.host_start, from_aggregator.host_start) << input;
    ASSERT_EQ(from_url.host_end, from_aggregator.host_end) << input;
    ASSERT_EQ(from_url.pathname_start, from_aggregator.pathname_start) << input;
  }
  SUCCEED();
}
