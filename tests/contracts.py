import copy, json, pathlib
from jsonschema import Draft202012Validator
root=pathlib.Path(__file__).resolve().parents[1]/"contracts"
schema=json.loads((root/"vg01-report.schema.json").read_text())
valid=json.loads((root/"vg01-report.example.json").read_text())
Draft202012Validator.check_schema(schema)
validator=Draft202012Validator(schema)
validator.validate(valid)
for path, value in [
    (("schemaVersion",),2), (("input","channels"),2),
    (("input","sampleRateHz"),96000), (("candidates",),[None]*4),
]:
    bad=copy.deepcopy(valid)
    obj=bad
    for key in path[:-1]: obj=obj[key]
    obj[path[-1]]=value
    assert not validator.is_valid(bad), path
missing=copy.deepcopy(valid); del missing['original']
assert not validator.is_valid(missing)
print("PASS: valid contract; 5 malformed reports rejected")
