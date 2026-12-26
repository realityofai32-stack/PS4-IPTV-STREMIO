"""Preview content from a JSON file (PREVIEW_R2=<file>, PREVIEW_R2_MEDIA=<folder with media/>): V7's interface beside
its design with the same titles. Local comparison only: neither the file nor its pictures are part of the project.
Used by mock_source.py (the addresses) and session.sh (the watch history)."""
import base64, json, os, re, time

D = json.load(open(os.environ['PREVIEW_R2']))
MEDIA = os.environ['PREVIEW_R2_MEDIA']
T = {t['id']: t for t in D['titles']}
FILMS = D['films'] + [i for b in D['board'] if not b['series'] for i in b['items'] if i not in D['films']]
SERIES = D['series'] + [i for b in D['board'] if b['series'] for i in b['items'] if i not in D['series']]
GROUPS = sorted({c['group'] for c in D['channels']})
GENRES = lambda ids: sorted({T[i]['genre'] for i in ids})


def art(base, path):
    return f'{base}/r2/{os.path.basename(path)}' if path else ''


def file(name):
    f = os.path.join(MEDIA, os.path.basename(name))
    return open(f, 'rb').read() if os.path.isfile(f) else None


def rate(t):
    return str(t['rate']).replace(',', '.')


def number(i):   # Xtream ids are numbers
    return 1000 + FILMS.index(i) if i in FILMS else 5000 + SERIES.index(i)


def episodes(t):
    e = D['episodes'].get(t['id'])
    return e or [{'n': n, 'title': f'{n}. Bölüm', 'plot': '', 'thumb': '', 'min': 45} for n in range(1, 9)]


def xtream(q, base):
    a = q.get('action', [''])[0]
    films, shows = GENRES(FILMS), GENRES(SERIES)
    if a == 'get_live_categories':
        return [{'category_id': str(i + 1), 'category_name': n, 'parent_id': 0} for i, n in enumerate(GROUPS)]
    if a in ('get_vod_categories', 'get_series_categories'):
        return [{'category_id': str(i + 1), 'category_name': n, 'parent_id': 0} for i, n in enumerate(films if 'vod' in a else shows)]
    if a == 'get_live_streams':
        return [{'num': c['no'], 'stream_id': i + 1, 'name': c['name'], 'stream_icon': art(base, c['logo']),
                 'category_id': str(GROUPS.index(c['group']) + 1), 'epg_channel_id': c['id'], 'tv_archive': 0}
                for i, c in enumerate(D['channels'])]
    if a == 'get_vod_streams':
        return [{'stream_id': number(i), 'name': T[i]['title'], 'stream_icon': art(base, T[i]['poster']), 'rating': rate(T[i]),
                 'added': str(1700000000 - n), 'category_id': str(films.index(T[i]['genre']) + 1), 'container_extension': 'mp4',
                 'year': str(T[i]['year'])} for n, i in enumerate(FILMS)]
    if a == 'get_series':
        return [{'series_id': number(i), 'name': T[i]['title'], 'cover': art(base, T[i]['poster']), 'plot': T[i]['plot'],
                 'genre': T[i]['genre'], 'rating': rate(T[i]), 'last_modified': str(1700000000 - n), 'releaseDate': f"{T[i]['year']}-03-01",
                 'backdrop_path': [art(base, T[i]['art'])] if T[i]['art'] else [],
                 'category_id': str(shows.index(T[i]['genre']) + 1)} for n, i in enumerate(SERIES)]
    if a == 'get_vod_info':
        t = T[FILMS[int(q['vod_id'][0]) - 1000]]
        return {'info': {'plot': t['plot'], 'genre': t['genre'], 'director': t['by'], 'cast': t['cast'],
                         'releasedate': f"{t['year']}-03-01", 'cover_big': art(base, t['poster']), 'duration_secs': (t['min'] or 0) * 60,
                         'backdrop_path': [art(base, t['art'])] if t['art'] else [], 'rating': rate(t)},
                'movie_data': {'stream_id': int(q['vod_id'][0]), 'name': t['title'], 'container_extension': 'mp4'}}
    if a == 'get_series_info':
        n = int(q['series_id'][0])
        t = T[SERIES[n - 5000]]
        info = {'name': t['title'], 'cover': art(base, t['poster']), 'plot': t['plot'], 'genre': t['genre'], 'cast': t['cast'],
                'director': t['by'], 'rating': rate(t), 'releaseDate': f"{t['year']}-03-01",
                'backdrop_path': [art(base, t['art'])] if t['art'] else [], 'episode_run_time': str(t['min'] or '')}
        return {'info': info, 'seasons': [], 'episodes': {str(s): [
            {'id': str(n * 1000 + s * 100 + e['n']), 'season': s, 'episode_num': e['n'], 'title': e['title'], 'container_extension': 'mp4',
             'info': {'plot': e['plot'], 'duration_secs': (e['min'] or 45) * 60, 'movie_image': art(base, e['thumb'])}}
            for e in episodes(t)] for s in range(1, t['s'] + 1)}}
    if a == 'get_short_epg':
        c = D['channels'][int(q['stream_id'][0]) - 1]
        end, rows = int(time.time()) + c['left'] * 60, []
        b = lambda s: base64.b64encode(s.encode()).decode()
        for k, name in enumerate([c['now'], c['next'], c['later']]):
            if name:
                start = end + (k - 1) * 3600
                rows.append({'id': str(k), 'title': b(name), 'description': b(c.get('about', '') if k == 0 else ''),
                             'start_timestamp': str(start), 'stop_timestamp': str(start + 3600)})
        return {'epg_listings': rows}
    return None


def item(i, base):
    t = T[i]
    return {'id': i, 'type': 'series' if t['series'] else 'movie', 'name': t['title'], 'poster': art(base, t['poster']),
            'releaseInfo': str(t['year']), 'imdbRating': rate(t), 'genres': [t['genre']], 'description': t['plot']}


def manifest(which):
    c = [{'type': 'series' if b['series'] else 'movie', 'id': f'board{n}', 'name': b['name']} for n, b in enumerate(D['board'])]
    c += [{'type': 'movie', 'id': 'films', 'name': 'Filmler'}, {'type': 'series', 'id': 'shows', 'name': 'Diziler'}]
    return {'id': f'preview.r2{which}', 'version': '1.0.0', 'name': D.get('addons', {'a': 'Atlas', 'b': 'Orion Community Streams'})[which],
            'resources': ['catalog', 'meta', 'stream'], 'types': ['movie', 'series'], 'idPrefixes': list(T),
            'catalogs': c if which == 'a' else []}


def catalog(cid, base):
    ids = FILMS if cid == 'films' else SERIES if cid == 'shows' else D['board'][int(cid[5:])]['items']
    return [item(i, base) for i in ids]


def meta(i, base):
    t = T[i]
    m = item(i, base)
    m.update({'director': [t['by']] if t['by'] else [], 'cast': [c.strip() for c in t['cast'].split(',') if c.strip()],
              'background': art(base, t['art'])})
    if t['min']:
        m['runtime'] = f"{t['min']} min"
    if t['series']:
        m['videos'] = [{'id': f"{i}:{s}:{e['n']}", 'season': s, 'episode': e['n'], 'title': e['title'], 'overview': e['plot'],
                        'thumbnail': art(base, e['thumb'])} for s in range(1, t['s'] + 1) for e in episodes(t)]
    return m


def streams(which, url):
    """the file's own list of an add-on's streams, None: mock_source.py's"""
    rows = D.get('streams', {}).get(which)
    size = lambda text: int(float(re.search(r'([\d.]+) [GM]B', text)[1]) * (1 << 30 if ' GB' in text else 1 << 20))
    return rows and [{'url': f'{url}?{which}{n}&size={size(text)}', 'name': name, 'description': text,
                      'behaviorHints': {'filename': text.split('\n')[0]}} for n, (name, text) in enumerate(rows)]


def library(base, xtream_ids):
    """history.json's entries and favorites.json's, for an Xtream profile or an add-on one"""
    def entry(c, k):
        if c.get('live'):
            n = int(c['id'][2:])
            ch = D['channels'][n]
            return {'type': 'live', 'id': str(n + 1), 'name': ch['name'], 'icon': art(base, ch['logo']), 'watchedAt': 1764500000 - k,
                    'activity': 200 - k}
        t = T[c['id']]
        pos, length = c.get('pos', 0) * 60, (c.get('min') or t['min'] or 0) * 60
        e = {'watchedAt': 1764500000 - k, 'activity': 200 - k, 'position': pos, 'duration': length, 'watched': 'izlendi' in c.get('note', ''),
             'ext': 'mp4', 'icon': art(base, t['poster'])}
        if not t['series']:
            return {**e, 'type': 'movie', 'id': str(number(t['id'])) if xtream_ids else t['id'], 'name': t['title']}
        s, n = c.get('s', 1), c.get('e', 1)
        sid = str(number(t['id'])) if xtream_ids else t['id']
        return {**e, 'type': 'series', 'id': str(int(sid) * 1000 + s * 100 + n) if xtream_ids else f'{sid}:{s}:{n}', 'seriesId': sid,
                'seriesName': t['title'], 'season': s, 'episode': n, 'name': c.get('name') or f'{n}. Bölüm', 'upNext': bool(c.get('next'))}
    cw = [entry(c, k) for k, c in enumerate(D['cw'])]
    recent = [entry(c, 20 + k) for k, c in enumerate(D['recent'])]
    seen, history = set(), []
    for e in cw + recent:
        if (e['type'], e['id']) not in seen:
            seen.add((e['type'], e['id']))
            history.append(e)
    fav = {'movie': [], 'series': [], 'live': []}
    for i in [i for i in ('dune', 'interstellar', 'shogun', 'severance', 'perfect') if i in T] or FILMS[:4]:
        fav['series' if T[i]['series'] else 'movie'].append(
            str(number(i)) if xtream_ids else i)
    if xtream_ids:
        fav['live'] = [str(n + 1) for n, c in enumerate(D['channels']) if c.get('fav')]
    return {'seq': 300, 'history': history, 'progress': [e for e in history if e['type'] != 'live']}, fav


def downloads(base, root, profile):
    """a downloads manifest with every state; the finished ones are sparse files of their size"""
    gb = 1 << 30
    rows = [('batman', 0, 'paused', '', 14.7, 9.1), ('shogun', 6, 'paused', '', 3.1, 1.3), ('whiplash', 0, 'paused', 'network', 7.2, 2.4),
            ('alien', 0, 'failed', 'no_space', 11.0, 0.8), ('interstellar', 0, 'completed', '', 12.6, 12.6), ('shogun', 5, 'completed', '', 3.0, 3.0),
            ('perfect', 0, 'completed', '', 6.8, 6.8)]
    items = []
    for n, (tid, ep, state, problem, total, got) in enumerate(rows):
        if tid not in FILMS and tid not in SERIES:
            continue
        t, cid = T[tid], str(number(tid) * 1000 + 100 + ep if ep else number(tid))
        kind = 'episode' if ep else 'movie'
        name = f'{kind}_{cid}.mp4'
        items.append({'key': f'{profile}|{kind}|{cid}', 'type': kind, 'profileId': profile, 'profileName': 'Ev', 'contentId': cid,
                      'seriesId': str(number(tid)), 'seriesName': t['title'], 'season': 1, 'episode': ep, 'title': f'{ep}. Bölüm' if ep else t['title'],
                      'year': t['year'], 'extension': 'mp4', 'poster': art(base, t['poster']), 'file': name, 'state': state, 'problem': problem,
                      'neededBytes': int(11 * gb), 'availableBytes': int(6 * gb), 'expectedBytes': int(total * gb),
                      'downloadedBytes': int(got * gb), 'durableBytes': int(got * gb), 'createdAt': 1764500000, 'completedAt': 1764500000 + n, 'order': n})
        folder = os.path.join(root, 'temp' if state != 'completed' else 'episodes' if ep else 'movies')
        os.makedirs(folder, exist_ok=True)
        with open(os.path.join(folder, name + ('' if state == 'completed' else '.part')), 'wb') as f:
            f.truncate(int(got * gb))
    os.makedirs(os.path.join(root, 'metadata'), exist_ok=True)
    json.dump({'version': 1, 'items': items}, open(os.path.join(root, 'metadata', 'downloads.json'), 'w'))
