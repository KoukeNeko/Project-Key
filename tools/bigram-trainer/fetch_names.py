"""People and fictional characters' names in Traditional Chinese from Wikidata (CC0), as terms for supplement.py listed.
Usage: fetch_names.py > names.tsv    (word TAB wikidata:<item>; needs opencc-python-reimplemented)"""
import json, re, sys, time, urllib.parse, urllib.request
import opencc

sys.stdout.reconfigure(encoding="utf-8", newline="\n")
to_trad = opencc.OpenCC("s2t")
han = re.compile(r"[一-鿿]{2,6}")
# Each query stays under the service's 60 s limit and 10 MB reply; people of Japan are too many for one, so they go by sex and the item's last digit.
GROUPS = {
    "taiwan": ["?p wdt:P27 wd:Q865 ; wdt:P31 wd:Q5 ."],
    "japan": [f'?p wdt:P27 wd:Q17 ; wdt:P31 wd:Q5 ; wdt:P21 wd:{sex} . FILTER(STRENDS(STR(?p), "{digit}"))'
              for sex in ("Q6581097", "Q6581072") for digit in "0123456789"],
    "character": [f"?p wdt:P31 wd:{kind} ." for kind in ("Q80447738", "Q87576284", "Q1569167", "Q15632617", "Q15773347")],
}

def ask(where):
    query = ("SELECT ?p ?lang ?l WHERE { " + where +
             ' ?p rdfs:label ?l . BIND(lang(?l) AS ?lang) FILTER(?lang IN ("zh-tw", "zh-hant", "zh-hk", "zh")) }')
    url = "https://query.wikidata.org/sparql?format=json&query=" + urllib.parse.quote(query)
    for attempt in range(4):
        try:
            request = urllib.request.Request(url, headers={"User-Agent": "corpus-fetch/1.0"})
            return json.load(urllib.request.urlopen(request, timeout=120))["results"]["bindings"]
        except Exception as error:
            print(where, error, file=sys.stderr)
            time.sleep(20 * (attempt + 1))
    return []

ORDER = ["zh-tw", "zh-hant", "zh-hk", "zh"]
for group, wheres in GROUPS.items():
    best = {}
    for where in wheres:
        for row in ask(where):
            item, lang, label = row["p"]["value"].rsplit("/", 1)[1], row["lang"]["value"], row["l"]["value"]
            if item not in best or ORDER.index(lang) < ORDER.index(best[item][0]):
                best[item] = (lang, label)
    count = 0
    for item, (lang, label) in sorted(best.items()):
        label = to_trad.convert(label) if lang == "zh" else label
        if han.fullmatch(label):  # names with a dot, Latin letters or a bracketed note are left out
            print(f"{label}\twikidata:{item}:{group}")
            count += 1
    print(group, count, "of", len(best), file=sys.stderr)
