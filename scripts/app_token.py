#!/usr/bin/env python3
"""Git credential helper of .github/workflows/engine.yml: each time git asks, a new token of the GitHub App in APP_ID and APP_KEY, for this repository alone.
Without an App it hands out the workflow's own GH_TOKEN, which may push anything but a change to a workflow."""
import base64
import json
import os
import subprocess
import sys
import tempfile
import time
import urllib.request

REPOSITORY = os.environ.get('GITHUB_REPOSITORY', 'potoo-app/nxnative')


def encoded(data): return base64.urlsafe_b64encode(data).rstrip(b'=')


def signed(claims, key):
    said = encoded(b'{"alg":"RS256","typ":"JWT"}') + b'.' + encoded(json.dumps(claims).encode())
    with tempfile.NamedTemporaryFile() as file:   # readable by its owner alone
        file.write(key.encode())
        file.flush()
        signature = subprocess.run(['openssl', 'dgst', '-sha256', '-sign', file.name], input=said, capture_output=True, check=True).stdout
    return (said + b'.' + encoded(signature)).decode()


def ask(path, bearer, body=None):
    request = urllib.request.Request(f'https://api.github.com/{path}', None if body is None else json.dumps(body).encode(), {'Authorization': f'Bearer {bearer}', 'Accept': 'application/vnd.github+json'})
    with urllib.request.urlopen(request, timeout=60) as answer: return json.load(answer)


def app_token(app, key):
    now = int(time.time())
    app_itself = signed({'iss': app, 'iat': now - 60, 'exp': now + 300}, key)
    installation = ask(f'repos/{REPOSITORY}/installation', app_itself)['id']
    return ask(f'app/installations/{installation}/access_tokens', app_itself, {'repositories': [REPOSITORY.rpartition('/')[2]], 'permissions': {'contents': 'write', 'workflows': 'write'}})['token']


def main():
    if sys.argv[1:] != ['get']: return
    app, key = os.environ.get('APP_ID'), os.environ.get('APP_KEY')
    print(f'username=x-access-token\npassword={app_token(app, key) if app and key else os.environ["GH_TOKEN"]}')


if __name__ == '__main__': main()
