#include "store.h"

#include <charconv>
#include <chrono>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {

// Log format. Lengths come first, so keys and values may hold any bytes:
//   S <expires_at> <key length> <value length>\n<key><value>\n
//   D <key length>\n<key>\n
void write_set(std::ostream& out, const std::string& key, const std::string& value,
               std::int64_t expires_at) {
    out << "S " << expires_at << ' ' << key.size() << ' ' << value.size() << '\n'
        << key << value << '\n';
}

void write_del(std::ostream& out, const std::string& key) {
    out << "D " << key.size() << '\n' << key << '\n';
}

// Reads exactly `length` bytes. `remaining` stops a damaged length field from
// causing a huge allocation.
bool read_bytes(std::istream& in, std::uintmax_t length, std::uintmax_t remaining,
                std::string& out) {
    if (length > remaining) return false;
    out.resize(static_cast<std::size_t>(length));
    in.read(out.data(), static_cast<std::streamsize>(length));
    return static_cast<std::uintmax_t>(in.gcount()) == length;
}

}  // namespace

std::int64_t Store::system_clock_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

Store::Store(std::size_t capacity, std::string log_path, Clock clock)
    : capacity_(capacity), log_path_(std::move(log_path)), clock_(std::move(clock)) {
    if (capacity_ == 0) throw std::invalid_argument("capacity must be at least 1");
    if (!log_path_.empty()) {
        replay_log();
        open_log();
    }
}

std::optional<std::string> Store::get(const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = find_live(key);
    if (it == entries_.end()) return std::nullopt;
    entries_.splice(entries_.begin(), entries_, it);  // mark as most recently used
    return it->value;
}

void Store::set(const std::string& key, const std::string& value,
                std::optional<std::int64_t> ttl_ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::int64_t expires_at = kNeverExpires;
    if (ttl_ms) {
        const std::int64_t now = clock_();
        if (*ttl_ms <= 0 || *ttl_ms > std::numeric_limits<std::int64_t>::max() - now) {
            throw std::invalid_argument("ttl is out of range");
        }
        expires_at = now + *ttl_ms;
    }
    put(key, value, expires_at);
}

bool Store::del(const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = find_live(key);
    if (it == entries_.end()) return false;
    log_del(key);
    erase(it);
    return true;
}

std::optional<std::int64_t> Store::incr(const std::string& key) {
    // One lock covers the read and the write, so no other thread can get in
    // between and cause a lost update.
    std::lock_guard<std::mutex> lock(mutex_);
    std::int64_t number = 0;
    std::int64_t expires_at = kNeverExpires;

    auto it = find_live(key);
    if (it != entries_.end()) {
        const std::string& text = it->value;
        const char* end = text.data() + text.size();
        auto [parsed_to, error] = std::from_chars(text.data(), end, number);
        if (error != std::errc() || parsed_to != end) return std::nullopt;
        expires_at = it->expires_at;
    }
    if (number == std::numeric_limits<std::int64_t>::max()) return std::nullopt;

    ++number;
    put(key, std::to_string(number), expires_at);
    return number;
}

std::int64_t Store::ttl_ms(const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = find_live(key);
    if (it == entries_.end()) return -2;
    if (it->expires_at == kNeverExpires) return -1;
    return it->expires_at - clock_();
}

std::size_t Store::size() {
    std::lock_guard<std::mutex> lock(mutex_);
    remove_expired();
    return entries_.size();
}

// ---- helpers: the caller holds mutex_ ----

bool Store::is_expired(const Entry& entry) const {
    return entry.expires_at != kNeverExpires && entry.expires_at <= clock_();
}

// Expired keys are removed when someone looks for them ("lazy expiry").
Store::EntryList::iterator Store::find_live(const std::string& key) {
    auto found = index_.find(key);
    if (found == index_.end()) return entries_.end();
    if (is_expired(*found->second)) {
        erase(found->second);
        return entries_.end();
    }
    return found->second;
}

void Store::put(const std::string& key, const std::string& value, std::int64_t expires_at) {
    auto found = index_.find(key);
    if (found != index_.end()) {
        auto it = found->second;
        it->value = value;
        it->expires_at = expires_at;
        entries_.splice(entries_.begin(), entries_, it);
    } else {
        if (entries_.size() >= capacity_) {
            // The eviction is logged before the new key. Replaying the log then
            // removes the same key, even though reads are never logged.
            log_del(entries_.back().key);
            erase(std::prev(entries_.end()));
        }
        entries_.push_front(Entry{key, value, expires_at});
        index_[key] = entries_.begin();
    }
    log_set(entries_.front());
}

void Store::erase(EntryList::iterator it) {
    index_.erase(it->key);
    entries_.erase(it);
}

void Store::remove_expired() {
    for (auto it = entries_.begin(); it != entries_.end();) {
        auto next = std::next(it);
        if (is_expired(*it)) erase(it);
        it = next;
    }
}

// ---- persistence ----

void Store::open_log() {
    log_.open(log_path_, std::ios::binary | std::ios::app);
    if (!log_) throw std::runtime_error("cannot open log file: " + log_path_);
}

// flush() hands the data to the operating system, so it survives this program
// crashing. It does not survive a power cut: that needs fsync, which is slower.
void Store::log_set(const Entry& entry) {
    if (!log_.is_open()) return;
    write_set(log_, entry.key, entry.value, entry.expires_at);
    log_.flush();
    if (!log_) throw std::runtime_error("cannot write to log file");
}

void Store::log_del(const std::string& key) {
    if (!log_.is_open()) return;
    write_del(log_, key);
    log_.flush();
    if (!log_) throw std::runtime_error("cannot write to log file");
}

void Store::replay_log() {
    namespace fs = std::filesystem;
    if (!fs::exists(log_path_)) return;

    const std::uintmax_t file_size = fs::file_size(log_path_);
    std::uintmax_t valid_up_to = 0;  // end of the last complete record
    {
        std::ifstream in(log_path_, std::ios::binary);
        if (!in) throw std::runtime_error("cannot read log file: " + log_path_);

        char type = 0;
        while (in.get(type)) {
            std::int64_t expires_at = 0;
            std::uintmax_t key_length = 0;
            std::uintmax_t value_length = 0;
            std::string key;
            std::string value;

            if (type == 'S') {
                in >> expires_at >> key_length >> value_length;
            } else if (type == 'D') {
                in >> key_length;
            } else {
                break;
            }
            if (!in || in.get() != '\n') break;
            if (!read_bytes(in, key_length, file_size, key)) break;
            if (!read_bytes(in, value_length, file_size, value)) break;
            if (in.get() != '\n') break;
            valid_up_to = static_cast<std::uintmax_t>(in.tellg());

            // log_ is not open yet, so put() writes nothing here.
            const bool is_live = type == 'S' && !is_expired(Entry{"", "", expires_at});
            if (is_live) {
                put(key, value, expires_at);
            } else if (auto found = index_.find(key); found != index_.end()) {
                erase(found->second);
            }
        }
    }
    // A crash can leave half a record at the end. Cut it off, so that new
    // records are not appended after damaged data.
    if (valid_up_to < file_size) fs::resize_file(log_path_, valid_up_to);
}

void Store::compact() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!log_.is_open()) return;
    remove_expired();

    const std::string temp_path = log_path_ + ".tmp";
    {
        std::ofstream out(temp_path, std::ios::binary | std::ios::trunc);
        // Oldest first, so that replaying rebuilds the same order.
        for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
            write_set(out, it->key, it->value, it->expires_at);
        }
        out.flush();
        if (!out) throw std::runtime_error("cannot write compacted log");
    }
    // The old log stays complete until the rename replaces it.
    log_.close();
    std::error_code error;
    std::filesystem::rename(temp_path, log_path_, error);
    open_log();
    if (error) throw std::runtime_error("cannot replace log file: " + error.message());
}
