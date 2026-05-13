// =============================================================================
// app/kv_cache/main.cpp
// 综合应用：线程安全的并发 KV 缓存
// =============================================================================
//
// 使用组件：
//   - folly::Synchronized<T>        (ch03) — 保护 TTL 索引和统计数据
//   - folly::ConcurrentHashMap      (ch04) — 主存储结构（高并发读写）
//   - folly::dynamic + toJson       (ch05) — 缓存内容的 JSON 序列化导出
//   - folly::Try<T>                 (ch06) — Get/Set/Delete 的错误处理
//   - folly::CPUThreadPoolExecutor  (ch02) — 后台过期清理线程
//
// 功能：
//   - Get(key) → Try<string>：命中则返回值，未命中或已过期返回错误
//   - Set(key, value, ttl_ms)：设置值及过期时间
//   - Delete(key)：删除条目
//   - Evict()：清理已过期的条目（后台自动运行）
//   - Dump()：将所有有效条目序列化为 JSON 字符串
// =============================================================================

#include <folly/Synchronized.h>
#include <folly/Try.h>
#include <folly/concurrency/ConcurrentHashMap.h>
#include <folly/dynamic.h>
#include <folly/json.h>
#include <glog/logging.h>

#include <atomic>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

using Clock     = std::chrono::steady_clock;
using TimePoint = std::chrono::time_point<Clock>;

// -----------------------------------------------------------------------------
// 缓存条目
// -----------------------------------------------------------------------------
struct CacheEntry {
    std::string value;
    TimePoint   expires_at;

    bool is_expired() const {
        return Clock::now() >= expires_at;
    }
};

// -----------------------------------------------------------------------------
// KVCache 实现
// -----------------------------------------------------------------------------
class KVCache {
public:
    explicit KVCache(int evict_interval_ms = 100) : running_(true) {
        // 后台清理线程
        evict_thread_ = std::thread([this, evict_interval_ms]() {
            while (running_.load(std::memory_order_acquire)) {
                std::this_thread::sleep_for(
                    std::chrono::milliseconds(evict_interval_ms));
                evict();
            }
        });
    }

    ~KVCache() {
        running_.store(false, std::memory_order_release);
        if (evict_thread_.joinable()) evict_thread_.join();
    }

    // Set：设置 key-value，ttl_ms 毫秒后过期（0 = 永不过期）
    void set(const std::string& key, std::string value, int ttl_ms = 0) {
        TimePoint expires = ttl_ms > 0
            ? Clock::now() + std::chrono::milliseconds(ttl_ms)
            : TimePoint::max();

        store_.insert_or_assign(key, CacheEntry{std::move(value), expires});

        stats_.withWLock([](Stats& s) { ++s.set_count; });
    }

    // Get：返回 Try<string>，未命中或过期返回失败
    folly::Try<std::string> get(const std::string& key) {
        auto it = store_.find(key);
        if (it == store_.end()) {
            stats_.withWLock([](Stats& s) { ++s.miss_count; });
            return folly::Try<std::string>(
                folly::make_exception_wrapper<std::out_of_range>(
                    "key not found: " + key));
        }

        if (it->second.is_expired()) {
            store_.erase(key);
            stats_.withWLock([](Stats& s) {
                ++s.miss_count;
                ++s.evict_count;
            });
            return folly::Try<std::string>(
                folly::make_exception_wrapper<std::runtime_error>(
                    "key expired: " + key));
        }

        stats_.withWLock([](Stats& s) { ++s.hit_count; });
        return folly::Try<std::string>(it->second.value);
    }

    // Delete：删除 key，返回是否存在
    bool del(const std::string& key) {
        auto count = store_.erase(key);
        return count > 0;
    }

    // Evict：清理所有过期条目（后台线程定期调用）
    int evict() {
        int evicted = 0;
        // ConcurrentHashMap 迭代器是弱一致的，适合这种"扫描并删除"场景
        for (auto it = store_.begin(); it != store_.end(); ++it) {
            if (it->second.is_expired()) {
                store_.erase(it->first);
                ++evicted;
            }
        }
        if (evicted > 0) {
            stats_.withWLock([evicted](Stats& s) {
                s.evict_count += evicted;
            });
        }
        return evicted;
    }

    // Dump：将所有有效条目序列化为 JSON
    std::string dump() const {
        folly::dynamic entries = folly::dynamic::object();
        for (const auto& [key, entry] : store_) {
            if (!entry.is_expired()) {
                entries[key] = entry.value;
            }
        }
        return folly::toPrettyJson(entries);
    }

    // 统计信息
    struct Stats {
        int hit_count   = 0;
        int miss_count  = 0;
        int set_count   = 0;
        int evict_count = 0;
    };

    Stats get_stats() const {
        return stats_.copy();
    }

    size_t size() const { return store_.size(); }

private:
    folly::ConcurrentHashMap<std::string, CacheEntry> store_;
    folly::Synchronized<Stats>                         stats_;
    std::atomic<bool>                                  running_;
    std::thread                                        evict_thread_;
};

// -----------------------------------------------------------------------------
// 演示
// -----------------------------------------------------------------------------
int main(int argc, char* argv[]) {
    google::InitGoogleLogging(argv[0]);
    gflags::ParseCommandLineFlags(&argc, &argv, true);

    std::cout << "=========================================\n";
    std::cout << "  App: Concurrent KV Cache               \n";
    std::cout << "=========================================\n\n";

    KVCache cache(50);  // 50ms 清理间隔

    // [1] 基本 Get/Set/Delete
    std::cout << "[1] 基本操作:\n";
    cache.set("user:1001", R"({"name":"Alice","age":30})");
    cache.set("user:1002", R"({"name":"Bob","age":25})");
    cache.set("config:timeout", "5000");

    auto r1 = cache.get("user:1001");
    std::cout << "  get(user:1001): " << (r1.hasValue() ? r1.value() : "miss") << "\n";

    auto r2 = cache.get("user:9999");
    std::cout << "  get(user:9999): " << (r2.hasValue() ? r2.value() : "miss → " + r2.exception().what()) << "\n";

    cache.del("user:1002");
    std::cout << "  del(user:1002): " << (!cache.get("user:1002").hasValue() ? "ok" : "still exists") << "\n";

    // [2] TTL 过期验证
    std::cout << "\n[2] TTL 过期验证:\n";
    cache.set("session:abc", "token_xyz", 80);  // 80ms 后过期
    std::cout << "  立即 get: " << (cache.get("session:abc").hasValue() ? "hit" : "miss") << "\n";
    std::this_thread::sleep_for(std::chrono::milliseconds(120));  // 等 TTL 过期
    std::cout << "  120ms 后 get: " << (cache.get("session:abc").hasValue() ? "hit" : "expired") << "\n";

    // [3] 并发读写压测
    std::cout << "\n[3] 并发读写（4 写 + 4 读）:\n";
    std::vector<std::thread> threads;
    std::atomic<int> hits{0}, misses{0};

    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&cache, t]() {
            for (int i = 0; i < 50; ++i) {
                cache.set("k_" + std::to_string(t * 50 + i),
                          "v_" + std::to_string(i), 500);
            }
        });
    }
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&cache, &hits, &misses]() {
            for (int i = 0; i < 100; ++i) {
                auto r = cache.get("k_" + std::to_string(i));
                if (r.hasValue()) hits.fetch_add(1, std::memory_order_relaxed);
                else              misses.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }
    for (auto& t : threads) t.join();

    auto stats = cache.get_stats();
    std::cout << "  set=" << stats.set_count
              << " hit=" << stats.hit_count
              << " miss=" << stats.miss_count << "\n";

    // [4] JSON 导出
    std::cout << "\n[4] JSON 导出（前 3 个 key）:\n";
    // 只展示原始 key（不含 k_ 批量 key）
    KVCache snapshot;
    snapshot.set("product:101", R"({"name":"Widget","price":9.99})");
    snapshot.set("product:102", R"({"name":"Gadget","price":24.99})");
    snapshot.set("flag:dark_mode", "true");
    std::cout << snapshot.dump() << "\n";

    return 0;
}
