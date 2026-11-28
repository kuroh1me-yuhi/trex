"""Fab 商店公开搜索（免登录只读）→ 免费素材候选清单。

用法：
  python Tools/resources/fab_search.py grass meadow --type material --max 12

输出：build/fab/<query>.json + 控制台 markdown 表（标题 / 卖家 / 标价 / 链接 / 缩略图）。
注意：Fab 的公开 API 只提供元数据；**下载需要 Epic 账号认领**（Launcher / Fab 面板里 Add to library），
认领后文件落到 %ProgramData%/Epic/EpicGamesLauncher/VaultCache，再由 import_env_* 脚本入库。
"""

from __future__ import annotations

import json
import sys
import urllib.parse
import urllib.request
from pathlib import Path

API = "https://www.fab.com/i/listings/search"
UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) dsh-fab-search/1.0"


def search(query: str, listing_type: str, limit: int) -> list[dict]:
    items: list[dict] = []
    cursor = None
    while len(items) < limit:
        params = {"q": query, "listing_types": listing_type}
        if cursor:
            params["cursor"] = cursor
        url = API + "?" + urllib.parse.urlencode(params)
        req = urllib.request.Request(url, headers={"User-Agent": UA, "Accept": "application/json"})
        with urllib.request.urlopen(req, timeout=60) as resp:
            data = json.loads(resp.read().decode("utf-8"))
        for row in data.get("results", []):
            price = (row.get("startingPrice") or {}).get("price")
            thumb = ""
            thumbs = row.get("thumbnails") or []
            if thumbs:
                images = thumbs[0].get("images") or []
                if images:
                    thumb = max(images, key=lambda i: i.get("width", 0)).get("url", "")
            items.append(
                {
                    "title": row.get("title"),
                    "uid": row.get("uid"),
                    "url": "https://www.fab.com/listings/" + str(row.get("uid")),
                    "seller": (row.get("user") or {}).get("sellerName"),
                    "price": price,
                    "free": price == 0,
                    "rating": (row.get("ratings") or {}).get("averageRating"),
                    "tags": [t.get("name") for t in (row.get("tags") or [])][:8],
                    "thumbnail": thumb,
                    "type": row.get("listingType"),
                }
            )
            if len(items) >= limit:
                break
        cursor = data.get("cursors", {}).get("next")
        if not cursor or not data.get("results"):
            break
    return items


def main(argv: list[str]) -> int:
    queries = []
    listing_type = "material"
    limit = 12
    i = 1
    while i < len(argv):
        a = argv[i]
        if a == "--type":
            listing_type = argv[i + 1]
            i += 2
        elif a == "--max":
            limit = int(argv[i + 1])
            i += 2
        else:
            queries.append(a)
            i += 1
    if not queries:
        queries = ["grass"]

    outdir = Path("build/fab")
    outdir.mkdir(parents=True, exist_ok=True)
    for q in queries:
        rows = search(q, listing_type, limit)
        slug = "".join(c if c.isalnum() else "_" for c in q)
        (outdir / f"{slug}.json").write_text(
            json.dumps(rows, ensure_ascii=False, indent=2), encoding="utf-8"
        )
        free = [r for r in rows if r["free"]]
        print(f"\n## {q}  ({len(rows)} 条，免费 {len(free)})\n")
        print("| 标题 | 卖家 | 价格 | 评级 | 标签 | 链接 |")
        print("|---|---|---|---|---|---|")
        for r in rows:
            price = "免费" if r["free"] else f"{r['price']} CNY"
            tags = ", ".join(t for t in r["tags"] if t)[:40]
            print(f"| {r['title']} | {r['seller']} | {price} | {r['rating']} | {tags} | {r['url']} |")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
