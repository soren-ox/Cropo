"""Isolated offline worker. Only JSON crosses the UTF-8 pipes, no screenshot is passed."""
import json
import re
import sys

import ctranslate2
import sentencepiece

# Short labels lack the sentence context of the OPUS training corpus. Keep
# common controls consistent across menus, alerts and keyboard hint panels.
TERMS = {
    "file": "文件", "edit": "编辑", "view": "视图", "help": "帮助", "tools": "工具",
    "new": "新建", "open": "打开", "close": "关闭", "save": "保存", "save as": "另存为",
    "save changes": "保存更改", "save your changes": "保存更改", "cancel": "取消",
    "apply": "应用", "confirm": "确认", "ok": "确定", "yes": "是", "no": "否",
    "copy": "复制", "paste": "粘贴", "cut": "剪切", "undo": "撤销", "redo": "重做",
    "delete": "删除", "select all": "全选", "search": "搜索", "settings": "设置",
    "preferences": "偏好设置", "download": "下载", "upload": "上传", "share": "分享",
    "download for windows": "下载 Windows 版", "language": "语言", "translate": "翻译",
    "home": "首页", "back": "返回", "next": "下一步", "continue": "继续", "done": "完成",
    "sign in": "登录", "sign out": "退出登录", "sign up": "注册", "password": "密码",
    "good morning": "早上好", "good afternoon": "下午好", "good evening": "晚上好",
    "hello": "你好", "hello world": "你好，世界", "welcome": "欢迎", "thank you": "谢谢",
}


def clean(value):
    value = re.sub(r"\s+([。！？；：、，])", r"\1", value)
    value = re.sub(r"(?<=[\u3400-\u9fff])\s+(?=[\u3400-\u9fff])", "", value)
    value = re.sub(r"(?<=[\u3400-\u9fff])([,!?;:])\s*",
                   lambda m: m[1].translate(str.maketrans(",!?;:", "，！？；：")), value)
    return re.sub(r"(?<=[\u3400-\u9fff])\.$", "。", value)


def translate(text):
    if len(text) > 12000:
        raise ValueError("Invalid request")
    pair = "en_zh"
    tokenizer = sentencepiece.SentencePieceProcessor(model_file=pair + "/sentencepiece.model")
    # Keep the original line boundaries. Split long runs before the model's input limit.
    lines, fragments, positions = text.split("\n"), [], []
    translated = [[] for _ in lines]
    for index, line in enumerate(lines):
        term = TERMS.get(line.casefold().rstrip("!.…:"))
        if term:
            translated[index].append(term + ("！" if line.endswith("!") else ""))
            continue
        if not re.search(r"[A-Za-z\u3400-\u9fff]", line):
            translated[index].append(line)
            continue
        tokens = tokenizer.encode(line, out_type=str)
        while tokens:
            end = min(180, len(tokens))
            if end < len(tokens):
                end = next((i for i in range(end, 60, -1)
                            if tokens[i - 1] in "。！？.!?;；"), end)
            fragments.append(tokens[:end])
            positions.append(index)
            tokens = tokens[end:]
    if fragments:
        engine = ctranslate2.Translator(pair + "/model", device="cpu", compute_type="int8",
                                      inter_threads=1, intra_threads=3)
        results = engine.translate_batch(fragments, beam_size=3, max_batch_size=8,
                                         max_decoding_length=480, no_repeat_ngram_size=4,
                                         disable_unk=True)
        for index, result in zip(positions, results):
            # OPUS target tokens can be outside the source SentencePiece vocabulary.
            value = "".join(result.hypotheses[0]).replace("\u2581", " ").strip()
            translated[index].append(clean(value))
    return "\n".join("".join(parts) for parts in translated)


request = json.load(sys.stdin)
json.dump({"text": translate(request["text"])}, sys.stdout)
