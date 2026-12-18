#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Compare two local Windows release DLLs using synthetic keys, no TSF registration."""
import argparse
import ctypes as c
import json
from pathlib import Path
from queue import Empty, Queue
import tempfile
from concurrent.futures import ThreadPoolExecutor
from time import perf_counter_ns

# Frozen before the full-list comparison. Do not generate a missing candidate.
CASES = [
    ("xianliu", "", "限流"), ("xianliu", "平台为什么", "限流"),
    ("xianliu", "医生诊断患者患有", "腺瘤"), ("xianliu", "仙剑系列我最喜欢", "仙六"),
    ("quanli", "滥用手中的", "权力"), ("quanli", "依法维护公民的", "权利"),
    ("gongshi", "数学课需要记住这个", "公式"), ("gongshi", "我们今天来是为了谈", "公事"),
    ("jilu", "刷新世界", "纪录"), ("jilu", "用笔仔细", "记录"),
    ("shijie", "走向", "世界"), ("shijie", "姐姐的同门", "师姐"),
    ("shiyan", "做一个科学", "实验"), ("shiyan", "遵守自己的", "誓言"),
    ("yiyi", "提出", "异议"), ("yiyi", "这件事很有", "意义"),
    ("zhidao", "我想", "知道"), ("zhidao", "老师悉心", "指导"),
]
# Additional synthetic inputs not used for tuning.
HOLDOUT = [
    ("daima", "程序员正在编写", "代码"), ("daima", "朋友帮我", "代买"),
    ("jiaoshi", "学生走进", "教室"), ("jiaoshi", "她是一名人民", "教师"),
    ("chengshi", "他为人很", "诚实"), ("chengshi", "我们居住的", "城市"),
    ("youxiang", "请发到我的电子", "邮箱"), ("youxiang", "汽车的", "油箱"),
    ("dianli", "需要充足的", "电力"), ("dianli", "准备参加毕业", "典礼"),
    ("shouji", "我买了新", "手机"), ("shouji", "他喜欢", "收集"),
]


class Buffer(c.Structure):
    _fields_ = [("data", c.c_void_p), ("length", c.c_size_t)]


class Engine:
    def __init__(self, image, root, resources):
        self.dll = c.CDLL(str(image.resolve()))
        self.dll.zapime_open.restype = c.c_uint64
        self.dll.zapime_request.restype = Buffer
        self.dll.zapime_library.restype = Buffer
        self.models = str(resources / "Ranking")
        self.library = str(root / "synthetic.sqlite3")
        data = json.dumps(dict(resources=str(resources), cache=str(root / "cache"),
                               data=str(root / "data"), private=True)).encode()
        self.handle = c.c_uint64(self.dll.zapime_open(data, c.c_size_t(len(data))))
        if not self.handle.value:
            raise RuntimeError("test engine open failed")

    def call(self, fn, obj, *args):
        payload = json.dumps(obj, ensure_ascii=False).encode()
        b = fn(*args, payload, c.c_size_t(len(payload)))
        try:
            result = json.loads(c.string_at(b.data, b.length))
            if "error" in result:
                raise RuntimeError("synthetic operation failed")
            return result
        finally:
            self.dll.zapime_buffer_free(b)

    def rank(self, context, words):
        self.dll.zapime_windows_rank.restype = Buffer
        result = self.call(self.dll.zapime_windows_rank, dict(
            resources=self.models, context=context, words=words, stage="desktop"))
        if not result["scored"]:
            raise RuntimeError("missing ranking evidence")
        return result["pick"]

    def type_code(self, code, timings=None, queue=None, context=""):
        self.call(self.dll.zapime_request, dict(op="reset"), self.handle)
        for ch in code:
            start = perf_counter_ns()
            view = self.call(self.dll.zapime_request, dict(op="key", text=ch), self.handle)
            self.call(self.dll.zapime_library, dict(db=self.library, op="lookup", code=view["code"]))
            count = 0
            for exact in view.get("exact", [])[:8]:
                if not exact:
                    break
                count += 1
            words = view["candidates"][:count]
            if queue is not None:
                try:
                    queue.get_nowait()
                except Empty:
                    pass
                if count >= 2:
                    queue.put_nowait((context, words))
            if timings is not None:
                timings.append((perf_counter_ns() - start) / 1e6)
        return view["candidates"], words


def percentiles(values):
    return [round(sorted(values)[int((len(values)-1)*p)], 3) for p in (.5, .95, .99)]


def compare(old, new, cases, label):
    before, after, latency = [], [], []
    for index, (code, context, expected) in enumerate(cases):
        original, _ = old.type_code(code)
        order, words = new.type_code(code)
        assert original == order, "first list changed"
        before.append(original.index(expected)+1 if expected in original else 0)
        if len(words) >= 2:
            start = perf_counter_ns()
            pick = new.rank(context, words)
            latency.append((perf_counter_ns()-start)/1e6)
            order.insert(0, order.pop(pick))
        after.append(order.index(expected)+1 if expected in order else 0)
        print(label, index, "rank", before[-1], after[-1])
    for name, ranks in [("before", before), ("after", after)]:
        print(label, name, "total", len(ranks), "first", ranks.count(1),
              "top5", sum(0 < r <= 5 for r in ranks), "missing", ranks.count(0))
    if latency:
        print(label, "scoring_ms", percentiles(latency), "max_ms", round(max(latency), 3))


def timed(engine, background):
    # Saturated typing. The replaceable slot approximates contention only.
    # Timings include FFI, JSON and a synthetic SQLite lookup, not TSF/paint.
    queue = Queue(1) if background else None
    scored, timings = [], []

    def run():
        while (job := queue.get()) is not None:
            scored.append(engine.rank(*job))

    with ThreadPoolExecutor(max_workers=1) as pool:
        if background:
            worker = pool.submit(run)
        try:
            for code, context, _ in CASES + HOLDOUT:
                engine.type_code(code, timings, queue, context)
        finally:
            if background:
                queue.put(None, timeout=10)
                worker.result()
                assert scored, "no concurrent scoring"
    print("concurrent" if background else "baseline", len(timings), "keys_ms",
          percentiles(timings), "worker_calls", len(scored))
    return timings


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("resources", type=Path)
    args = parser.parse_args()
    # SQLite is thread-local. Keep the library thread short-lived so its files
    # are closed before the temporary directory is removed on Windows.
    def probe(directory):
        old = Engine(args.baseline, directory / "old", args.resources.resolve())
        new = Engine(args.candidate, directory / "new", args.resources.resolve())
        compare(old, new, CASES, "development")
        compare(old, new, HOLDOUT, "holdout")
        batches = {False: [], True: []}
        for active in (False, True, True, False, False, True):
            batches[active].extend(timed(new if active else old, active))
        for active, values in batches.items():
            print("combined", active, len(values), percentiles(values))
        for engine in (old, new):
            engine.dll.zapime_close(engine.handle)

    with tempfile.TemporaryDirectory() as temp, ThreadPoolExecutor(max_workers=1) as pool:
        pool.submit(probe, Path(temp).resolve()).result()
