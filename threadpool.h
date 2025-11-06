//
//  threadpool.h
//
//  Copyright (c) 2019 Yuji Hirose. All rights reserved.
//  MIT License
//

#ifndef CPPHTTPLIB_THREADPOOL_H
#define CPPHTTPLIB_THREADPOOL_H

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

namespace threadpool {

// Lock-free queue implementation
template <typename T>
class LockFreeQueue {
private:
    struct Node {
        std::shared_ptr<T> data;
        std::atomic<Node*> next;
        Node() : next(nullptr) {}
        Node(T const& data_) : data(std::make_shared<T>(data_)), next(nullptr) {}
        Node(T&& data_) : data(std::make_shared<T>(std::move(data_))), next(nullptr) {}
    };

    std::atomic<Node*> head_;
    std::atomic<Node*> tail_;

public:
    LockFreeQueue() {
        Node* dummy = new Node;
        head_.store(dummy);
        tail_.store(dummy);
    }

    ~LockFreeQueue() {
        while (Node* old_head = head_.load()) {
            head_.store(old_head->next);
            delete old_head;
        }
    }

    void push(T new_value) {
        Node* new_node = new Node(std::move(new_value));
        Node* old_tail = tail_.load();
        while (true) {
            Node* tail_next = old_tail->next.load();
            if (tail_next == nullptr) {
                if (old_tail->next.compare_exchange_weak(tail_next, new_node)) {
                    tail_.compare_exchange_strong(old_tail, new_node);
                    return;
                }
            } else {
                tail_.compare_exchange_weak(old_tail, tail_next);
            }
        }
    }

    bool try_pop(T& value) {
        Node* old_head = head_.load();
        while (true) {
            Node* head_next = old_head->next.load();
            if (head_next == nullptr) {
                return false;
            }
            if (head_.compare_exchange_weak(old_head, head_next)) {
                value = std::move(*head_next->data);
                delete old_head;
                return true;
            }
        }
    }

    std::shared_ptr<T> try_pop() {
        Node* old_head = head_.load();
        while (true) {
            Node* head_next = old_head->next.load();
            if (head_next == nullptr) {
                return std::shared_ptr<T>();
            }
            if (head_.compare_exchange_weak(old_head, head_next)) {
                std::shared_ptr<T> res = head_next->data;
                delete old_head;
                return res;
            }
        }
    }
};

class pool {
public:
    pool() : shutdown_(false) {}
    pool(const pool &) = delete;
    pool& operator=(const pool &) = delete;

    ~pool() {
        if (!shutdown_) {
            shutdown();
        }
    }

    void start(size_t n = 0) {
        if (n == 0) {
            n = std::thread::hardware_concurrency();
            if (n == 0) {
                n = 4; // Default to 4 threads if hardware concurrency is not available
            }
        }

        threads_.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            threads_.emplace_back(std::thread(worker(*this)));
        }
    }

    void shutdown() {
        shutdown_.store(true, std::memory_order_release);
        for (auto& t : threads_) {
            if (t.joinable()) {
                t.join();
            }
        }
    }

    void enqueue(std::function<void()> fn) {
        jobs_.push(std::move(fn));
    }

private:
    struct worker {
        worker(pool &pool) : pool_(pool) {}

        void operator()() {
            std::function<void()> fn;
            while (!pool_.shutdown_.load(std::memory_order_acquire)) {
                if (pool_.jobs_.try_pop(fn)) {
                    fn();
                } else {
                    // Yield to other threads if no job is available
                    std::this_thread::yield();
                }
            }
            // Process remaining jobs after shutdown
            while (pool_.jobs_.try_pop(fn)) {
                fn();
            }
        }

        pool &pool_;
    };
    friend struct worker;

    std::vector<std::thread> threads_;
    LockFreeQueue<std::function<void()>> jobs_;
    std::atomic<bool> shutdown_;
};

}; // namespace threadpool

#endif // CPPHTTPLIB_THREADPOOL_H
