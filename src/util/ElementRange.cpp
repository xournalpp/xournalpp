#include "util/ElementRange.h"

#include <algorithm>     // for all_of
#include <charconv>      // for from_chars
#include <cstddef>       // for size_t
#include <stdexcept>     // for invalid_argument, logic_error
#include <string>        // for basic_string, string
#include <string_view>   // for string_view
#include <system_error>  // for errc

#include "util/i18n.h"  // for _

namespace {

constexpr bool isAsciiSpace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

constexpr bool isAsciiDigit(char c) noexcept { return c >= '0' && c <= '9'; }

constexpr std::string_view trimAscii(std::string_view sv) noexcept {
    while (!sv.empty() && isAsciiSpace(sv.front())) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && isAsciiSpace(sv.back())) {
        sv.remove_suffix(1);
    }
    return sv;
}

size_t parsePositiveToken(std::string_view digits) {
    if (digits.empty() || !std::all_of(digits.begin(), digits.end(), isAsciiDigit)) {
        throw std::invalid_argument(_("ElementRange::parse(): invalid element range."));
    }
    size_t value = 0;
    const auto [ptr, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), value);
    if (ec == std::errc::result_out_of_range) {
        throw std::invalid_argument(_("ElementRange::parse(): given element index is larger than maximum count."));
    }
    if (ec != std::errc{} || ptr != digits.data() + digits.size()) {
        throw std::invalid_argument(_("ElementRange::parse(): invalid element range."));
    }
    return value;
}

}  // namespace

/**
 * @brief Parse a string of page ranges.
 *
 * This function parses a string of page ranges into a vector of pairs of page
 * numbers. A page range is of the form n, n-, -m, n-m where n, m are positive
 * integers. The input - is also accepted. Page ranges are separated by `,`, `;`
 * and `:`. Whitespace is ignored. The parameter 'pageCount' is the largest page
 * number that may be refered to. The function silently corrects page numbers
 * equal to 0 or larger than pageCount by truncating to the nearest
 * acceptable integer.
 *
 * Example input and output:
 *
 *     parse("1, 2-, -3, 4-5, -, 0-42", 10)
 *     ===>
 *     {0, 0}, {1, 9}, {0, 2}, {3, 4}, {0, 9}, {0, 9}
 *
 * Note that the page numbers are parsed in the format 1 - pageCount
 * (permissive) and the return values are in the range 0 - (pageCount-1).
 *
 * @param s The string containing page ranges to parse.
 * @param maxCount The largest element index that is possible to refer to.
 * @exception std::logic_error If `pageCount == 0`.
 * @exception std::invalid_argument If the input doesn't match any acceptable
 * page ranges.
 * @return A vector containing the page ranges.
 */
ElementRangeVector ElementRange::parse(const std::string& s, size_t maxCount) {
    ElementRangeVector entries;
    if (maxCount == 0) {
        throw std::logic_error("ElementRange::parse(): maxCount is zero.");
    }

    const std::string_view input(s);
    size_t start = 0;
    do {
        const size_t sepPos = input.find_first_of(",;:", start);
        const std::string_view rawToken =
                (sepPos == std::string_view::npos) ? input.substr(start) : input.substr(start, sepPos - start);
        const std::string_view token = trimAscii(rawToken);

        ElementRangeEntry entry;
        const size_t dashPos = token.find('-');
        if (dashPos == std::string_view::npos) {
            entry.first = parsePositiveToken(token);
            entry.last = entry.first;
        } else {
            const std::string_view left = trimAscii(token.substr(0, dashPos));
            const std::string_view right = trimAscii(token.substr(dashPos + 1));
            if (right.find('-') != std::string_view::npos) {
                throw std::invalid_argument(_("ElementRange::parse(): invalid element range."));
            }
            if (left.empty() && right.empty()) {
                entry.first = 1;
                entry.last = maxCount;
            } else if (left.empty()) {
                entry.first = 1;
                entry.last = parsePositiveToken(right);
            } else if (right.empty()) {
                entry.first = parsePositiveToken(left);
                entry.last = maxCount;
            } else {
                entry.first = parsePositiveToken(left);
                entry.last = parsePositiveToken(right);
            }
        }

        if (entry.first > maxCount || entry.last > maxCount) {
            throw std::invalid_argument(_("ElementRange::parse(): given element index is larger than maximum count."));
        }
        if (entry.last < entry.first) {
            throw std::invalid_argument(_("ElementRange::parse(): interval bounds must be in increasing order."));
        }
        if (entry.first == 0) {  // entry.last cannot be 0 unless entry.first is.
            throw std::invalid_argument(_("ElementRange::parse(): element indices start with 1"));
        }

        // decrease the ranges because they should start from 0 instead of 1
        entry.first--;  // Cannot already be 0
        entry.last--;   // Cannot already be 0
        entries.push_back(entry);

        if (sepPos == std::string_view::npos) {
            break;
        }
        start = sepPos + 1;
    } while (start < input.size());

    return entries;
}
