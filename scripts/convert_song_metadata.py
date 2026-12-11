#!/usr/bin/env python3
"""将官方 BPM 与公开时间 Excel 统计表转换为 DivaInGameSearch 内置 TOML 数据文件。"""

from __future__ import annotations

import argparse
import datetime
import pathlib
import re
from typing import Any

import openpyxl

# 有效难度列与输出 TOML 键名的对应关系。
DIFFICULTY_COLUMNS: list[tuple[int, str]] = [
    (3, "bpm_easy"),
    (4, "bpm_normal"),
    (5, "bpm_hard"),
    (6, "bpm_extreme"),
    (7, "bpm_ex_extreme"),
]

# 明确视为无有效谱面的占位文案。
IGNORED_BPM_TEXTS: set[str] = {"废弃谱面", "廢棄譜面", "-", "—", ""}


def escape_toml_string(text: str) -> str:
    """将文本转义为单行合法 TOML 双引号字符串；参数 text 为原始字符串。"""
    escaped = (
        text.replace("\\", "\\\\")
        .replace('"', '\\"')
        .replace("\r\n", "\n")
        .replace("\r", "\n")
        .replace("\n", "\\n")
        .replace("\t", "\\t")
    )
    return f'"{escaped}"'


def normalize_bpm_cell(value: Any) -> str | None:
    """规范化单个 BPM 单元格；参数 value 为 Excel 原始值，无效或废弃谱面返回 None。"""
    if value is None:
        return None
    if isinstance(value, bool):
        return None
    if isinstance(value, int):
        return str(value) if value > 0 else None
    if isinstance(value, float):
        if value <= 0:
            return None
        if value.is_integer():
            return str(int(value))
        return f"{value:.2f}".rstrip("0").rstrip(".")
    text = str(value).strip()
    if text in IGNORED_BPM_TEXTS:
        return None
    # 统一区间波浪号并去除多余空白。
    text = re.sub(r"\s*[～~]\s*", "~", text)
    return text


def normalize_date_cell(value: Any) -> str | None:
    """将 Excel 日期单元格转为 ISO YYYY-MM-DD；参数 value 为单元格原始值。"""
    if value is None:
        return None
    if isinstance(value, datetime.datetime):
        return value.strftime("%Y-%m-%d")
    if isinstance(value, datetime.date):
        return value.strftime("%Y-%m-%d")
    text = str(value).strip()
    if not text:
        return None
    match = re.fullmatch(r"(\d{4})[-/.](\d{1,2})[-/.](\d{1,2})", text)
    if match:
        y, m, d = int(match.group(1)), int(match.group(2)), int(match.group(3))
        return f"{y:04d}-{m:02d}-{d:02d}"
    return None


def convert_workbook(input_path: pathlib.Path, output_path: pathlib.Path) -> dict[str, int]:
    """读取 Excel 并写出 data/song_metadata.toml；参数 input_path/output_path 为源表与目标路径。"""
    wb = openpyxl.load_workbook(input_path, data_only=True)
    ws = wb["BPM"] if "BPM" in wb.sheetnames else wb.active

    entries: list[tuple[int, dict[str, Any]]] = []
    stats = {
        "total_songs": 0,
        "with_release_date": 0,
        "with_exex_release_date": 0,
        "with_bpm": 0,
        "per_difficulty_bpm": 0,
        "with_note": 0,
    }

    for r in range(2, ws.max_row + 1):
        row = [ws.cell(r, c).value for c in range(1, ws.max_column + 1)]
        if all(v is None for v in row):
            continue
        pvid_raw = row[0]
        if not isinstance(pvid_raw, (int, float)) or int(pvid_raw) <= 0:
            continue
        pvid = int(pvid_raw)
        title = str(row[1]).strip() if row[1] is not None else ""

        release_date = normalize_date_cell(row[8] if len(row) > 8 else None)
        exex_release_date = normalize_date_cell(row[9] if len(row) > 9 else None)
        note_raw = row[10] if len(row) > 10 else None
        note = str(note_raw).strip() if note_raw is not None and str(note_raw).strip() else None

        diff_bpms: dict[str, str] = {}
        for col_idx, key in DIFFICULTY_COLUMNS:
            if col_idx < len(row):
                norm = normalize_bpm_cell(row[col_idx])
                if norm is not None:
                    diff_bpms[key] = norm

        entry: dict[str, Any] = {
            "title": title,
            "release_date": release_date,
            "exex_release_date": exex_release_date,
            "diff_bpms": diff_bpms,
            "note": note,
        }
        entries.append((pvid, entry))

        stats["total_songs"] += 1
        if release_date:
            stats["with_release_date"] += 1
        if exex_release_date:
            stats["with_exex_release_date"] += 1
        if diff_bpms:
            stats["with_bpm"] += 1
            if len(set(diff_bpms.values())) > 1:
                stats["per_difficulty_bpm"] += 1
        if note:
            stats["with_note"] += 1

    entries.sort(key=lambda item: item[0])

    lines: list[str] = [
        "# 内置官方曲目发布日期与 BPM 数据（数据来源：hiki8man），由 scripts/convert_song_metadata.py 自动生成。",
        "# 此文件随 Mod 发行包更新；如需修正或为自制谱补充数据，请编辑 Mod 根目录的 song_metadata.toml。",
        "",
    ]

    for pvid, entry in entries:
        comment = entry["title"].replace("\r", " ").replace("\n", " ")
        lines.append(f"[song.{pvid}] # {comment}")
        if entry["release_date"]:
            lines.append(f"release_date = {escape_toml_string(entry['release_date'])}")
        if entry["exex_release_date"]:
            lines.append(f"exex_release_date = {escape_toml_string(entry['exex_release_date'])}")
        diff_bpms: dict[str, str] = entry["diff_bpms"]
        if diff_bpms:
            unique_vals = set(diff_bpms.values())
            if len(unique_vals) == 1:
                lines.append(f"bpm = {escape_toml_string(next(iter(unique_vals)))}")
            else:
                for _, key in DIFFICULTY_COLUMNS:
                    if key in diff_bpms:
                        lines.append(f"{key} = {escape_toml_string(diff_bpms[key])}")
        if entry["note"]:
            lines.append(f"note = {escape_toml_string(entry['note'])}")
        lines.append("")

    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text("\n".join(lines), encoding="utf-8", newline="\n")
    return stats


def main() -> None:
    """解析命令行参数并执行转换。"""
    parser = argparse.ArgumentParser(description="转换官方 BPM 与公开时间 Excel 为内置 TOML 数据。")
    parser.add_argument("--input", required=True, type=pathlib.Path, help="源 Excel 文件路径")
    parser.add_argument("--output", required=True, type=pathlib.Path, help="目标 TOML 文件路径")
    args = parser.parse_args()
    stats = convert_workbook(args.input, args.output)
    print(f"转换完成：{args.output}")
    for k, v in stats.items():
        print(f"  {k}: {v}")


if __name__ == "__main__":
    main()