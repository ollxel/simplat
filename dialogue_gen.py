import json
import requests
import time
import os
import re

# --- НАСТРОЙКИ ---
MODEL = "qwen2.5-coder:3b"
TOTAL_FRAGMENTS = 1500
BATCH_SIZE = 2               # По 2 штуки, чтобы точно не обрезалось
OUTPUT_DIR = "data/patroll/generated"
# -----------------

os.makedirs(OUTPUT_DIR, exist_ok=True)

SYSTEM_PROMPT = """You are a JSON array generator for a medieval ASCII game.
Generate a JSON array of dialogue fragments.

Each object must have exactly these keys:
- "id": unique string
- "category": "greeting" or "gossip" or "trade" or "faith" or "doubt" or "vision_rumor" or "build_talk" or "harvest" or "warning" or "farewell"
- "when_conditions": {"city": true, "min_trust": 0, "faith": null, "min_devotion": 0, "min_doubt": 0}
- "template_slots": ["line with {name} or {other}"]
- "effects": [{"type": "relationship", "target": "{other}", "delta": 5}]

Tone: sparse, agrarian, low-fantasy. At least 30% must have non-empty effects.
Return ONLY the raw JSON array."""

CATEGORIES = ["greeting", "gossip", "trade", "faith", "doubt", "vision_rumor", "build_talk", "harvest", "warning", "farewell"]

def generate_batch(batch_num, count, category):
    prompt = f"Generate exactly {count} unique fragments in the '{category}' category."

    payload = {
        "model": MODEL,
        "prompt": prompt,
        "system": SYSTEM_PROMPT,
        "format": "json",  # ВКЛЮЧЕНО! Гарантирует закрытые скобки.
        "stream": False,
        "keep_alive": "15m",
        "think": False,
        "options": {
            "temperature": 0.7,
            "num_predict": 1000,  # 1000 токенов хватит на 2 объекта с запасом
            "num_ctx": 2048
        }
    }

    try:
        # Увеличили таймаут до 120 секунд. На M1 Air может думать долго.
        response = requests.post("http://localhost:11434/api/generate", json=payload, timeout=120)
        response.raise_for_status()

        raw_text = response.json().get("response", "").strip()

        try:
            data = json.loads(raw_text)
        except json.JSONDecodeError:
            print(f"  ⚠️ Ошибка парсинга JSON. Сырой текст: {raw_text[:100]}...")
            return []

        if isinstance(data, dict):
            data = [data]

        for i, f in enumerate(data):
            if "id" not in f or not f["id"]:
                f["id"] = f"{category}_{batch_num}_{i}"
            f["id"] = f["id"] + f"_{int(time.time()*1000)%1000}"

        return data
    except requests.exceptions.Timeout:
        print(f"  ⏰ Таймаут (модель зависла). Пропускаем батч.")
        return []
    except Exception as e:
        print(f"  ❌ Ошибка: {e}")
        return []

all_fragments = []
current_file_idx = 0
fragments_in_file = 0
current_file_data = []

print(f"🚀 Старт. Модель: {MODEL}. Батч: {BATCH_SIZE}.")
print("Ожидаемое время: 15-25 минут. Не закрывай терминал.")

while len(all_fragments) < TOTAL_FRAGMENTS:
    cat_idx = len(all_fragments) % len(CATEGORIES)
    category = CATEGORIES[cat_idx]

    if len(all_fragments) % 20 == 0:
        print(f"  -> Сгенерировано {len(all_fragments)}/{TOTAL_FRAGMENTS}...")

    batch = generate_batch(len(all_fragments), BATCH_SIZE, category)

    if not batch:
        time.sleep(2)
        continue

    for frag in batch:
        current_file_data.append(frag)
        all_fragments.append(frag)
        fragments_in_file += 1

        if fragments_in_file == 75:
            filepath = f"{OUTPUT_DIR}/batch_{current_file_idx:02d}.json"
            with open(filepath, "w", encoding="utf-8") as f:
                json.dump(current_file_data, f, indent=2, ensure_ascii=False)
            print(f"  ✅ Сохранен {filepath}")

            current_file_idx += 1
            current_file_data = []
            fragments_in_file = 0

if current_file_data:
    filepath = f"{OUTPUT_DIR}/batch_{current_file_idx:02d}.json"
    with open(filepath, "w", encoding="utf-8") as f:
        json.dump(current_file_data, f, indent=2, ensure_ascii=False)
    print(f"  ✅ Сохранен {filepath} (остаток)")

print(f"🎉 Готово! Сгенерировано {len(all_fragments)} фрагментов.")
