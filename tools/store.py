"""Kabelpost in the Microsoft Store, through the submission API. Never prints
secrets - not the credentials, not the upload URL (it carries a key).

    python -I tools/store.py status
    python -I tools/store.py draft            fill the pending draft (or a new one) from
                                              packaging/store/listing.json, with build/store/*.msix
                                              and the screenshots; does not commit
    python -I tools/store.py commit           commit the pending draft and follow it
    python -I tools/store.py update <notes>   a later version: a new submission from the last
                                              one, its packages replaced by build/store/*.msix,
                                              release notes from the file <notes>; committed
    python -I tools/store.py discard          delete the pending draft

The credentials are an Entra app's with access to the Partner Center account:
MS_TENANT_ID, MS_CLIENT_ID and MS_CLIENT_SECRET, read from the file that
KABELPOST_STORE_ENV names (default C:\\Dev\\WattStrada\\deploy.env) - only those
three. Learned with Ember Pane: the age-rating questionnaire, the generative-AI
declaration and the restricted-capability reason are Partner Center's alone, so a
first submission is finished and submitted there; a failed commit cannot be
retried (discard the draft and make another), nor can a draft take files once
its upload URL has run out, a day or so after it was made.
"""
import glob, json, os, sys, tempfile, time, urllib.error, urllib.parse, urllib.request, zipfile

APP = '9N7J0WP9VJRK'
BASE = 'https://manage.devcenter.microsoft.com/v1.0/my/applications/' + APP
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STORE = os.path.join(ROOT, 'packaging', 'store')


def creds():
    wanted = {'MS_TENANT_ID', 'MS_CLIENT_ID', 'MS_CLIENT_SECRET'}
    found = {}
    with open(os.environ.get('KABELPOST_STORE_ENV', r'C:\Dev\WattStrada\deploy.env'), encoding='utf-8') as f:
        for line in f:
            line = line.strip()
            if '=' not in line or line.startswith('#'):
                continue
            k, v = line.split('=', 1)
            k = k.strip().removeprefix('export ').strip()
            if k in wanted:
                found[k] = v.strip().strip('"').strip("'")
    if set(found) != wanted:
        sys.exit('missing credentials')
    return found


def token():
    c = creds()
    body = urllib.parse.urlencode({
        'grant_type': 'client_credentials', 'client_id': c['MS_CLIENT_ID'],
        'client_secret': c['MS_CLIENT_SECRET'], 'resource': 'https://manage.devcenter.microsoft.com',
    }).encode()
    req = urllib.request.Request(f"https://login.microsoftonline.com/{c['MS_TENANT_ID']}/oauth2/token", body)
    return json.load(urllib.request.urlopen(req))['access_token']


def call(tok, method, url, data=None):
    body = json.dumps(data).encode() if data is not None else None
    req = urllib.request.Request(url, body, method=method)
    req.add_header('Authorization', 'Bearer ' + tok)
    if body is not None:
        req.add_header('Content-Type', 'application/json')
    try:
        raw = urllib.request.urlopen(req).read()
    except urllib.error.HTTPError as e:
        print('HTTP', e.code, e.read().decode(errors='replace')[:2000])
        raise
    return json.loads(raw) if raw else None


def packages():
    found = sorted(glob.glob(os.path.join(ROOT, 'build', 'store', 'Kabelpost-store-*.msix')))
    if not found:
        sys.exit('no packages: .\\build.ps1 -Platform x64 -Store, and -Platform ARM64')
    versions = {os.path.basename(p).rsplit('-', 1)[1] for p in found}
    if len(versions) != 1:
        sys.exit('packages of different versions in build/store: ' + ', '.join(sorted(versions)))
    return found


def fresh(name, taken):
    """name, or - as a file of that name is already there, to be replaced -
    the same with the time in it: one upload never reuses another's name."""
    if name not in taken:
        return name
    stem, dot, ext = name.rpartition('.')
    return f"{stem}-{time.strftime('%Y%m%d%H%M%S')}.{ext}"


def upload(url, files):
    """files: {name in the zip: path}. The zip goes to the blob the submission names."""
    path = os.path.join(tempfile.gettempdir(), 'kabelpost-store.zip')
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as z:
        for name, source in files.items():
            z.write(source, name)
    data = open(path, 'rb').read()
    req = urllib.request.Request(url, data, method='PUT')
    req.add_header('x-ms-blob-type', 'BlockBlob')
    urllib.request.urlopen(req).read()
    os.remove(path)
    print('uploaded', len(data), 'bytes:', ', '.join(files))


def follow(tok, sid):
    for _ in range(40):
        time.sleep(15)
        st = call(tok, 'GET', f'{BASE}/submissions/{sid}/status')
        print(time.strftime('%H:%M:%S'), st.get('status'), st.get('statusDetails', {}).get('errors') or '')
        if st.get('status') != 'CommitStarted':
            break


def status(tok):
    app = call(tok, 'GET', BASE)
    for label in ('lastPublishedApplicationSubmission', 'pendingApplicationSubmission'):
        s = app.get(label)
        if not s:
            print(label + ': none')
            continue
        sub = call(tok, 'GET', f"{BASE}/submissions/{s['id']}")
        print(f"{label}: {s['id']} status={sub.get('status')}")
        for p in sub.get('applicationPackages', []):
            print('   package', p.get('fileName'), p.get('version'), p.get('architecture'), p.get('fileStatus'))
        for lang, listing in sub.get('listings', {}).items():
            images = [i.get('fileName') for i in listing['baseListing'].get('images', [])]
            print('   listing', lang, repr(listing['baseListing'].get('title')), 'images', images)
        details = sub.get('statusDetails', {})
        for kind in ('errors', 'warnings'):
            for e in details.get(kind, []):
                print('  ', kind[:-1], e.get('code'), e.get('details'))


def pending_or_new(tok):
    app = call(tok, 'GET', BASE)
    pend = app.get('pendingApplicationSubmission')
    if pend:
        print('the pending draft', pend['id'])
        return call(tok, 'GET', f"{BASE}/submissions/{pend['id']}")
    sub = call(tok, 'POST', f'{BASE}/submissions')
    print('a new draft', sub['id'])
    return sub


def draft(tok):
    spec = json.load(open(os.path.join(STORE, 'listing.json'), encoding='utf-8'))
    sub = pending_or_new(tok)
    sid, upload_url = sub['id'], sub['fileUploadUrl']
    # A draft's upload URL runs out after a day or so, and the API gives no
    # new one: only a new draft has it. Told before anything is changed.
    expiry = urllib.parse.parse_qs(urllib.parse.urlparse(upload_url).query).get('se', [''])[0]
    if expiry and expiry < time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(time.time() + 600)):
        sys.exit(f'the draft can no longer take files (its upload URL ran out {expiry}): '
                 'store.py discard, then draft again')
    files = {}

    sub['applicationCategory'] = spec['category']
    sub['pricing']['priceId'] = 'Free'
    sub['visibility'] = 'Public'
    sub['targetPublishMode'] = 'Immediate'
    sub['notesForCertification'] = spec['notesForCertification']
    sub['allowTargetFutureDeviceFamilies'] = {'Desktop': True, 'Mobile': False, 'Xbox': False, 'Holographic': False}
    sub['allowMicrosoftDecideAppAvailabilityToFutureDeviceFamilies'] = False

    taken = {p.get('fileName') for p in sub.get('applicationPackages', [])}
    sub['applicationPackages'] = [p for p in sub.get('applicationPackages', []) if p.get('id')]
    for p in sub['applicationPackages']:
        p['fileStatus'] = 'PendingDelete'
    for path in packages():
        name = fresh(os.path.basename(path), taken)
        files[name] = path
        sub['applicationPackages'].append({'fileName': name, 'fileStatus': 'PendingUpload',
                                           'minimumDirectXVersion': 'None', 'minimumSystemRam': 'None'})

    listings = sub.setdefault('listings', {})
    for lang, text in spec['listings'].items():
        old = listings.get(lang, {}).get('baseListing', {})
        # Those the Store has taken in (they have an id) go by PendingDelete;
        # those only uploaded to a draft never committed are simply left out.
        images = [dict(i, fileStatus='PendingDelete') for i in old.get('images', []) if i.get('id')]
        taken = {i.get('fileName') for i in images}
        for shot, caption in zip(spec['screenshots'], text['captions']):
            # Each language's own, from tools/store-screenshots.ps1, or the
            # English one where it has none yet; named apart in the upload.
            path = os.path.join(STORE, 'Screenshots', lang, shot)
            if not os.path.exists(path):
                path = os.path.join(STORE, 'Screenshots', 'en-us', shot)
            name = fresh(f'screenshots/{lang}/{shot}', taken)
            files[name] = path
            images.append({'fileName': name, 'fileStatus': 'PendingUpload', 'imageType': 'Screenshot',
                           'description': caption})
        listings[lang] = {'baseListing': {
            'title': spec['title'], 'shortDescription': text['short'],
            'description': '\n\n'.join(text['description']), 'features': text['features'],
            'keywords': text['keywords'], 'releaseNotes': text['releaseNotes'],
            'copyrightAndTrademarkInfo': spec['copyright'], 'privacyPolicy': spec['privacyPolicy'],
            'websiteUrl': spec['website'], 'supportContact': spec['supportContact'], 'images': images,
            'licenseTerms': '', 'recommendedHardware': [], 'minimumHardware': [],
        }, 'platformOverrides': {}}
    # Languages no longer listed are dropped from the submission.
    for lang in [l for l in listings if l not in spec['listings']]:
        del listings[lang]

    sub.pop('fileUploadUrl', None)
    call(tok, 'PUT', f'{BASE}/submissions/{sid}', sub)
    print('draft filled')
    upload(upload_url, files)
    print('not committed: finish it in Partner Center (age ratings, generative AI, the runFullTrust reason)')


def commit(tok):
    app = call(tok, 'GET', BASE)
    pend = app.get('pendingApplicationSubmission')
    if not pend:
        sys.exit('no pending draft')
    call(tok, 'POST', f"{BASE}/submissions/{pend['id']}/commit")
    print('committed', pend['id'])
    follow(tok, pend['id'])


def update(tok, notes_file):
    app = call(tok, 'GET', BASE)
    if app.get('pendingApplicationSubmission'):
        sys.exit('a submission is already pending: ' + app['pendingApplicationSubmission']['id'])
    sub = call(tok, 'POST', f'{BASE}/submissions')
    sid, upload_url = sub['id'], sub['fileUploadUrl']
    print('created submission', sid)
    files = {}
    for p in sub['applicationPackages']:
        p['fileStatus'] = 'PendingDelete'
    for path in packages():
        name = os.path.basename(path)
        files[name] = path
        sub['applicationPackages'].append({'fileName': name, 'fileStatus': 'PendingUpload',
                                           'minimumDirectXVersion': 'None', 'minimumSystemRam': 'None'})
    notes = open(notes_file, encoding='utf-8').read().strip()
    for listing in sub.get('listings', {}).values():
        listing['baseListing']['releaseNotes'] = notes
    sub.pop('fileUploadUrl', None)
    call(tok, 'PUT', f'{BASE}/submissions/{sid}', sub)
    upload(upload_url, files)
    call(tok, 'POST', f'{BASE}/submissions/{sid}/commit')
    print('committed')
    follow(tok, sid)


def discard(tok):
    app = call(tok, 'GET', BASE)
    pend = app.get('pendingApplicationSubmission')
    if not pend:
        sys.exit('no pending draft')
    call(tok, 'DELETE', f"{BASE}/submissions/{pend['id']}")
    print('deleted', pend['id'])


if __name__ == '__main__':
    commands = {'status': status, 'draft': draft, 'commit': commit, 'discard': discard}
    if len(sys.argv) == 3 and sys.argv[1] == 'update':
        update(token(), sys.argv[2])
    elif len(sys.argv) == 2 and sys.argv[1] in commands:
        commands[sys.argv[1]](token())
    else:
        sys.exit(__doc__)
