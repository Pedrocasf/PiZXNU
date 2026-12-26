#!/usr/bin/env python3
"""Data for the Weather and Stocks of iOS 4.2.1, used by piload.py --net-apps.

Both ask iphone-wu.apple.com, which no longer answers. Here this computer does,
with what it gets from Open-Meteo (weather, places) and Yahoo Finance (prices,
charts, news). These see this computer's address and the places and symbols
asked for, and nothing else of what iOS sends, such as its device number.

The form of the answers was worked out from what the two programs read.
Yahoo's service is not a public one and may change; it has no market value,
price/earnings ratio or dividend without an account, so these stay empty.
Needs only the Python standard library.
"""
import concurrent.futures
import datetime
import json
import math
import re
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET

HOST = "iphone-wu.apple.com"
WEATHER = "https://api.open-meteo.com/v1/forecast?"
PLACES = "https://geocoding-api.open-meteo.com/v1/search?"
CHART = "https://query1.finance.yahoo.com/v8/finance/chart/"
SEARCH = "https://query1.finance.yahoo.com/v1/finance/search?"
KEEP = 60                       # seconds an answer is used again,
KEEP_DAYS = 600                 # and one that only has whole days
MOST = 40                       # places or symbols in one question
DAYS = 6                        # Weather takes six or nothing

# iOS keeps the id of a place as it gets it, so ours have all that is needed.
# These are the places that Weather comes with.
KNOWN = {"USCA0273|12797509": (37.323, -122.0322, "Cupertino"),
         "USNY0996|2459115": (40.7143, -74.006, "New York")}
PLACE = re.compile(r"pi:(-?\d{1,2}\.\d{1,4}):(-?\d{1,3}\.\d{1,4}):([\w.%~-]{1,200})", re.ASCII)
SYMBOL = re.compile(r"[A-Za-z0-9.^=&_-]{1,24}")

# WMO weather codes to the pictures' numbers: by day, by night.
PICTURES = {0: (32, 31), 1: (34, 33), 2: (30, 29), 3: (26, 26), 45: (20, 20), 48: (20, 20),
            51: (9, 9), 53: (9, 9), 55: (9, 9), 56: (8, 8), 57: (8, 8), 61: (11, 11), 63: (12, 12),
            65: (12, 12), 66: (10, 10), 67: (10, 10), 71: (14, 14), 73: (16, 16), 75: (41, 41),
            77: (13, 13), 80: (11, 11), 81: (12, 12), 82: (12, 12), 85: (46, 46), 86: (41, 41),
            95: (4, 4), 96: (3, 3), 99: (3, 3)}
# The list has room for a few letters: a symbol, or one of these.
SHORT = {"^DJI": "DOW J", "^IXIC": "NASDAQ", "^GSPC": "S&P 500"}
# What Stocks calls a range: Yahoo's range, and the time between two points.
RANGES = {"1d": ("1d", "5m"), "5d": ("5d", "30m"), "1m": ("1mo", "1d"), "3m": ("3mo", "1d"),
          "6m": ("6mo", "1d"), "1y": ("1y", "1d"), "2y": ("2y", "1wk")}


def moon(when):
    """The moon's phase, 0 (new) to 7, and how much of it is lit, in percent."""
    month = 29.530588853
    age = (when - 947182440) / 86400 % month / month        # new on 2000-01-06, 18:14 UTC
    return round(age * 8) % 8, round((1 - math.cos(2 * math.pi * age)) * 50)


def add(parent, name, text=None, **attributes):
    e = ET.SubElement(parent, name, {k: str(v) for k, v in attributes.items()})
    if text is not None:
        e.text = str(text)
    return e


def answer(root="response"):
    top = ET.Element(root)
    return top, add(top if root == "feed" else add(top, "result"), "list")


def number(value, digits=2):
    return "N/A" if value is None else "%.*f" % (digits, value)


class Apps:
    def __init__(self, log=None, fetch=None):
        self.log = log or (lambda text: None)
        self.fetch = fetch or self.download
        self.kept, self.lock = {}, threading.Lock()
        self.span = "6m"        # the chart looked at last; Stocks starts with this
        self.behind = concurrent.futures.ThreadPoolExecutor(4)

    @staticmethod
    def download(url):
        request = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0"})
        with urllib.request.urlopen(request, timeout=12) as f:
            return json.loads(f.read(8 << 20))

    def get(self, url, keep=KEEP, **query):
        """The answer to a question; asked once, also for several at a time."""
        url += urllib.parse.urlencode(query)
        now = time.monotonic()
        with self.lock:
            self.kept = {k: v for k, v in self.kept.items() if now < v[0]}
            known = self.kept.get(url)
            if known is None:
                answer = concurrent.futures.Future()
                self.kept[url] = now + keep, answer
        if known is not None:
            return known[1].result(30)
        try:
            data = self.fetch(url)
        except BaseException as e:
            # That there is no such thing is an answer, too.
            if getattr(e, "code", None) != 404:
                with self.lock:
                    self.kept.pop(url, None)
            answer.set_exception(e)
            raise
        answer.set_result(data)
        return data

    def ahead(self, symbols):
        """Get the charts of the listed stocks before they are tapped."""
        def work(symbol):
            try:
                self.history(symbol, *RANGES[self.span])
            except (OSError, ValueError, KeyError, IndexError, TypeError):
                pass

        for symbol in symbols[:MOST]:
            self.behind.submit(work, symbol)

    def each(self, work, items):
        """work() for all at once; those that fail are left out."""
        def one(item):
            try:
                return work(item)
            except (OSError, ValueError, KeyError, IndexError, TypeError, AttributeError) as e:
                self.log("apps: nothing for %s (%s)" % (ascii(item)[:60], e))
                return None

        items = items[:MOST]
        if not items:
            return []
        with concurrent.futures.ThreadPoolExecutor(12) as pool:
            return [r for r in pool.map(one, items) if r is not None]

    def page(self, method, path, body):
        """One request of iOS's: (status, type, contents)."""
        bad = "400 Bad Request", "text/plain", b"Not understood\n"
        if method != "POST" or not path.startswith("/dgw?") or b"<!" in body:
            return bad
        try:
            query = ET.fromstring(body).find("query")
            kind = query.get("type")
        except (ET.ParseError, AttributeError):
            return bad
        work = {"getforecastbylocationid": self.forecasts, "getlocationid": self.places,
                "getquotes": self.quotes, "getchart": self.chart, "getsymbol": self.symbols,
                "getnews": self.news}.get(kind)
        self.log("apps: %s" % ascii(kind))
        if work is None:
            return bad
        try:
            top = work(query)
        except (OSError, ValueError, KeyError, IndexError, TypeError, AttributeError) as e:
            self.log("apps: %s failed (%s)" % (kind, e))
            return "502 Bad Gateway", "text/plain", b"No answer\n"
        return "200 OK", "text/xml; charset=utf-8", \
            ET.tostring(top, encoding="utf-8", xml_declaration=True)

    # Weather

    def forecasts(self, query):
        top, found = answer()
        found.extend(self.each(self.forecast, [e.text or "" for e in query.iter("id")]))
        return top

    def forecast(self, place):
        if place in KNOWN:
            latitude, longitude, name = KNOWN[place]
        else:
            m = PLACE.fullmatch(place)
            if not m:
                raise ValueError("not a place of ours; add it again")
            latitude, longitude, name = float(m[1]), float(m[2]), urllib.parse.unquote(m[3])
        data = self.get(WEATHER, latitude=latitude, longitude=longitude, timezone="auto",
                        current="temperature_2m,weather_code,is_day", temperature_unit="fahrenheit",
                        daily="weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset",
                        forecast_days=DAYS)
        now, daily = data["current"], data["daily"]

        def clock(text):
            return text[11:13] + text[14:16]        # 2026-12-26T07:20 to 0720

        item = ET.Element("item")
        phase, lit = moon(time.time())
        add(item, "location", id=place, city=name)
        add(item, "units", temperature="F")
        add(item, "astronomy", sunrise=clock(daily["sunrise"][0]), sunset=clock(daily["sunset"][0]),
            moonphase=phase, moonfacevisible=lit)
        add(item, "condition", temp=round(now["temperature_2m"]), time=clock(now["time"]),
            code=PICTURES.get(now["weather_code"], (3200, 3200))[not now["is_day"]])
        add(item, "link", "https://open-meteo.com/")
        for i in range(DAYS):
            day = datetime.date.fromisoformat(daily["time"][i])
            add(item, "forecast", dayofweek=day.isoweekday() % 7 + 1,
                high=round(daily["temperature_2m_max"][i]), low=round(daily["temperature_2m_min"][i]),
                code=PICTURES.get(daily["weather_code"][i], (3200, 3200))[0])
        return item

    def places(self, query):
        top, found = answer()
        phrase = (query.findtext("phrase") or "").strip()
        language = re.match(r"[a-z]{2}", query.findtext("language") or "")
        if len(phrase) < 2:
            return top
        data = self.get(PLACES, name=phrase[:100], count=20, format="json",
                        language=language[0] if language else "en")
        for p in data.get("results", []):
            item = add(found, "item")
            name = urllib.parse.quote(p["name"], safe="")[:200]
            add(item, "id", "pi:%.4f:%.4f:%s" % (p["latitude"], p["longitude"], name))
            add(item, "city", p["name"])
            region = p.get("admin1")
            if region:
                add(item, "region", region)
                add(item, "regionname", region)
            add(item, "country", p.get("country_code", ""))
            add(item, "countryname", p.get("country", ""))
        return top

    # Stocks

    def history(self, symbol, span, step):
        if not SYMBOL.fullmatch(symbol):
            raise ValueError("not a symbol")
        data = self.get(CHART + urllib.parse.quote(symbol, safe="") + "?",
                        KEEP if step.endswith("m") else KEEP_DAYS, range=span, interval=step)
        data = data["chart"]["result"][0]
        columns = data["indicators"]["quote"][0]
        return data["meta"], [
            dict(zip(("time", "open", "close", "volume"), row)) for row in
            zip(data.get("timestamp", []), columns.get("open", []), columns.get("close", []),
                columns.get("volume", [])) if row[2] is not None]

    def quotes(self, query):
        top, found = answer()
        parts = set((query.findtext(".//parts") or "").split(","))
        # Stocks escapes them itself: %5EDJI
        symbols = [urllib.parse.unquote(e.text or "") for e in query.iter("symbol")]
        found.extend(self.each(lambda s: self.quote(s, parts), symbols))
        found.set("count", str(len(found)))
        self.ahead(symbols)
        return top

    @staticmethod
    def short(symbol, name):
        name = " ".join((name or "").split())
        return SHORT.get(symbol) or symbol.startswith("^") and name or symbol

    def quote(self, symbol, parts):
        meta, points = self.history(symbol, "1d", "5m")
        quote = ET.Element("quote")
        add(quote, "symbol", symbol)
        price, before = meta["regularMarketPrice"], meta.get("chartPreviousClose")
        session = meta["currentTradingPeriod"]["regular"]
        digits = meta.get("priceHint", 2)
        values = {
            "price": number(price, digits),
            "change": number(None if before is None else price - before, digits),
            "status": int(session["start"] <= time.time() < session["end"]),
            "name": meta.get("longName") or meta.get("shortName") or symbol,
            "sname": self.short(symbol, meta.get("shortName")),
            "exchange": meta.get("fullExchangeName") or "N/A",
            "high": number(meta.get("regularMarketDayHigh"), digits),
            "low": number(meta.get("regularMarketDayLow"), digits),
            "volume": number(meta.get("regularMarketVolume"), 0),
            "marketcap": "N/A", "peratio": "N/A", "dividendyield": "N/A",
            "link": "https://finance.yahoo.com/quote/" + urllib.parse.quote(symbol, safe=""),
        }
        if "fiftyTwoWeekLow" in meta and "fiftyTwoWeekHigh" in meta:
            values["yearrange"] = "%s - %s" % (number(meta["fiftyTwoWeekLow"], digits),
                                               number(meta["fiftyTwoWeekHigh"], digits))
        if "open" in parts:
            values["open"] = number(next((p["open"] for p in points if p["open"]), None), digits)
        if "averagedailyvolume" in parts:
            volumes = [p["volume"] for p in self.history(symbol, "3mo", "1d")[1] if p["volume"]]
            values["averagedailyvolume"] = number(
                sum(volumes) / len(volumes) if volumes else None, 0)
        for name, value in values.items():
            if name in parts:
                add(quote, name, value)
        return quote

    def chart(self, query):
        top, found = answer()
        span = query.findtext("range")
        symbol = urllib.parse.unquote(query.findtext("symbol") or "")
        meta, points = self.history(symbol, *RANGES[span])
        self.span = span
        session = meta["currentTradingPeriod"]["regular"]
        if span == "1d" and meta.get("tradingPeriods"):
            session = meta["tradingPeriods"][0][0]      # the day that is shown
        found.set("count", str(len(points)))
        about = add(found, "meta")
        add(about, "marketopen", session["start"])
        add(about, "marketclose", session["end"])
        add(about, "gmtoffset", meta["gmtoffset"])
        for p in points:
            add(found, "point", timestamp=p["time"], close="%.4f" % p["close"],
                volume=int(p["volume"] or 0))
        return top

    def symbols(self, query):
        top, found = answer()
        phrase = (query.findtext("phrase") or "").strip()
        if query.findtext("count") == "1" and SYMBOL.fullmatch(phrase):
            # Stocks asks this about each one it lists, one after the other;
            # quotes() has it already.
            found.extend(self.each(
                lambda s: self.quote(s, {"name", "sname", "exchange"}), [phrase]))
        elif phrase:
            data = self.get(SEARCH, q=phrase[:60], quotesCount=20, newsCount=0)
            for q in data.get("quotes", []):
                if SYMBOL.fullmatch(q.get("symbol", "")):
                    quote = add(found, "quote")
                    name = q.get("longname") or q.get("shortname") or q["symbol"]
                    add(quote, "symbol", q["symbol"])
                    add(quote, "name", name)
                    add(quote, "sname", self.short(q["symbol"], q.get("shortname")))
                    add(quote, "exchange", q.get("exchDisp") or "N/A")
        found.set("count", str(len(found)))
        return top

    def news(self, query):
        top, found = answer("feed")
        symbol = urllib.parse.unquote(query.findtext(".//symbol") or "")
        if SYMBOL.fullmatch(symbol):
            data = self.get(SEARCH, q=symbol, quotesCount=0, newsCount=10)
            for n in data.get("news", []):
                if n.get("link", "").startswith("https://"):
                    item = add(found, "item")
                    add(item, "id", n["uuid"])
                    add(item, "title", "%s (%s)" % (n["title"], n.get("publisher") or "None"))
                    add(item, "link", n["link"])
                    add(item, "timestamp", n["providerPublishTime"])
        found.set("count", str(len(found)))
        return top
