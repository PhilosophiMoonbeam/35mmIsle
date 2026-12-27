"""Materialize an admitted dependency tree without replacing unchanged files."""

import shutil


def copy_file(source, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)


def publish_tree(source, target, generated=()):
    # Revalidate every input on configure without forcing unchanged inputs to
    # rebuild. Only explicitly declared build outputs may survive outside input.
    target.mkdir(parents=True, exist_ok=True)
    if target.is_symlink():
        raise ValueError('private materialization root must not be a symlink')
    expected = {path.relative_to(source) for path in source.rglob('*')}
    for path in sorted(target.rglob('*'), key=lambda item: len(item.parts), reverse=True):
        if path.is_symlink():
            raise ValueError('unexpected symlink in private materialization: ' + str(path))
        relative = path.relative_to(target)
        if relative not in expected and relative.as_posix() not in generated:
            if path.is_dir():
                path.rmdir()
            else:
                path.unlink()
    for path in source.rglob('*'):
        destination = target / path.relative_to(source)
        if path.is_dir():
            destination.mkdir(parents=True, exist_ok=True)
        elif not destination.is_file() or destination.read_bytes() != path.read_bytes():
            copy_file(path, destination)
