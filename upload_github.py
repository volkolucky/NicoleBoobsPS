#!/usr/bin/env python3
import argparse
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
FILES = [
    '.gitignore', 'README.md', 'CMakeLists.txt', 'world.json',
    'build-linux.sh', 'build-windows.bat', 'start-server.sh', 'start-server.bat',
    'upload_github.py', 'upload_github.bat', 'src',
]


def normalize_remote(value):
    value = value.strip()
    name = r'[A-Za-z0-9_.-]+'
    if re.fullmatch(name + '/' + name, value):
        value = 'https://github.com/' + value
    if re.fullmatch(r'https://github\.com/' + name + '/' + name, value):
        return value
    if re.fullmatch(r'git@github\.com:' + name + '/' + name, value):
        return value
    raise ValueError('Укажи адрес вида https://github.com/имя/репозиторий.git или имя/репозиторий')


def git(*args, capture=False, check=True):
    return subprocess.run(['git', *args], cwd=ROOT, check=check, text=True,
                          stdout=subprocess.PIPE if capture else None).stdout


def main(argv=None):
    parser = argparse.ArgumentParser(description='Загрузить исходники в репозиторий GitHub')
    parser.add_argument('repository', nargs='?', help='например, username/nicoleboobsPS')
    args = parser.parse_args(argv)
    if not shutil.which('git'):
        raise RuntimeError('Git не найден. Установи Git и повтори запуск.')
    remote = normalize_remote(args.repository or input('Ссылка на репозиторий GitHub: '))
    for name in FILES:
        if not (ROOT / name).exists():
            raise RuntimeError('Не найден файл или каталог: ' + name)
    managed = False
    if (ROOT / '.git').exists():
        managed = git('config', '--local', '--get', 'publisher.managed', capture=True, check=False) == 'true\n'
        if not managed:
            raise RuntimeError('Здесь уже есть Git-репозиторий. Используй новый распакованный каталог.')
        current_remote = (git('remote', 'get-url', 'origin', capture=True, check=False) or '').strip()
        if current_remote != remote:
            raise RuntimeError('Ссылка не совпадает с origin из предыдущей попытки.')
        branch = (git('branch', '--show-current', capture=True) or '').strip()
        if branch != 'main':
            raise RuntimeError('Для продолжения скрипту нужна ветка main.')
    refs = git('ls-remote', '--heads', '--tags', remote, capture=True)
    remote_main = any(line.endswith('\trefs/heads/main') for line in refs.splitlines())
    if refs.strip() and not remote_main:
        raise RuntimeError('На GitHub нет ветки main. Скрипт не будет изменять репозиторий.')
    if managed and (git('diff', '--cached', '--name-only', capture=True) or '').strip():
        raise RuntimeError('В индексе уже есть изменения. Сначала заверши их вручную.')
    if not managed:
        git('init', '-b', 'main')
        git('config', '--local', 'publisher.managed', 'true')
        git('remote', 'add', 'origin', remote)
    if remote_main:
        git('fetch', '--no-tags', 'origin', 'refs/heads/main:refs/remotes/origin/main')
        result = subprocess.run(['git', 'show', 'refs/remotes/origin/main:CMakeLists.txt'],
                                cwd=ROOT, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        if result.returncode or 'project(nicoleboobsPS' not in result.stdout:
            raise RuntimeError('На GitHub находится другой проект. Изменения не отправлены.')
        if not managed:
            git('reset', '--mixed', 'refs/remotes/origin/main')
            tracked = subprocess.run(['git', 'ls-files', '-z'], cwd=ROOT, check=True,
                                     stdout=subprocess.PIPE).stdout
            for raw in tracked.split(b'\0'):
                if not raw:
                    continue
                path = Path(raw.decode('utf-8', errors='surrogateescape'))
                if path.parts[0] in ('LICENSE', 'licenses', 'tests'):
                    continue
                target = ROOT / path
                if not target.exists() and not target.is_symlink():
                    git('checkout-index', '--', str(path))
        else:
            result = subprocess.run(['git', 'merge-base', '--is-ancestor', 'refs/remotes/origin/main', 'HEAD'], cwd=ROOT)
            if result.returncode:
                raise RuntimeError('Ветка на GitHub изменилась. Сначала объедини изменения вручную.')
    for field, prompt in [('name', 'Имя автора коммита: '), ('email', 'Email автора коммита: ')]:
        result = subprocess.run(['git', 'config', '--get', 'user.' + field], cwd=ROOT,
                                text=True, stdout=subprocess.PIPE)
        if result.returncode or not result.stdout.strip():
            value = input(prompt).strip()
            if not value:
                raise ValueError('Значение не может быть пустым.')
            git('config', '--local', 'user.' + field, value)
    git('add', '--', *FILES)
    for obsolete in ('LICENSE', 'licenses', 'tests'):
        if not (ROOT / obsolete).exists():
            tracked = git('ls-files', '--', obsolete, capture=True)
            if tracked.strip():
                git('add', '-u', '--', obsolete)
    staged = subprocess.run(['git', 'diff', '--cached', '--quiet'], cwd=ROOT).returncode
    if staged == 1:
        git('commit', '-m', 'Update server source' if remote_main else 'Initial server source')
    elif staged != 0:
        raise RuntimeError('Не удалось проверить подготовленные файлы.')
    print('Отправляю исходники в GitHub...', flush=True)
    git('push', '-u', 'origin', 'main')
    print('Готово: исходники загружены.')


if __name__ == '__main__':
    try:
        main()
    except (ValueError, RuntimeError, subprocess.CalledProcessError) as error:
        print('Ошибка:', error, file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        print('\nОтменено.', file=sys.stderr)
        sys.exit(130)
