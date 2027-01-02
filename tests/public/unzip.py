"""No history.cpp or third-party dependencies. Input is the test work directory."""
import json, pathlib, sys, zipfile
root = pathlib.Path(sys.argv[1])
with zipfile.ZipFile(root / 'Workouts/.history/2027-01.csv.zip') as archive:
    assert archive.testzip() is None
    expected = json.loads((root / 'expected.json').read_text())
    names = [f'revisions/{i:06d}.csv' for i in range(2, 5)]
    assert archive.namelist() == names + ['manifest.tsv']
    for name, data in zip(names, expected):
        assert archive.getinfo(name).compress_type == zipfile.ZIP_DEFLATED
        assert archive.read(name) == bytes(data)
    (root / 'recovered.csv').write_bytes(archive.read(names[1]))
print('all members and independent CSV recovery passed')
