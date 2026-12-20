import os
import json


def load(items=[]):
    if items == None:
        return []
    return json.dumps(items)
