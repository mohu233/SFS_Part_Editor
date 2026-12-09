"""Native Unity Android object writer shared with the workspace Tiangong and Soyuz pack builders.

The supplied reference bundle supplies Android schemas and the SFS sprite shader.
This backend only uses generated pack metadata and user-supplied artwork.
"""

import base64
import copy
from decimal import Decimal
import hashlib
import json
import math
import struct

import UnityPy
from PIL import Image



def pointer(identifier=0):
    return {"m_FileID": 0, "m_PathID": identifier}


def xy(x=0, y=0):
    return {"x": x, "y": y}


def xyz(x=0, y=0, z=0):
    return {"x": x, "y": y, "z": z}


def value(number, variables):
    # The native composed-value parser accepts decimal notation for small positions.
    return {"input": format(Decimal(format(number, ".9g")), "f"), "variables": pointer(variables)}


def point(x, y, variables):
    return {"x": value(x, variables), "y": value(y, variables), "variables": pointer(variables)}


def label(text):
    return {"TranslatableName": text, "plainText": 1}


def links(data):
    if isinstance(data, dict):
        if "m_FileID" in data and "m_PathID" in data:
            if data["m_PathID"]:
                yield data
        else:
            for item in data.values():
                yield from links(item)
    elif isinstance(data, (tuple, list)):
        for item in data:
            yield from links(item)


def reference(number, variables=0, name=""):
    return {"localValue": number, "referenceToVariables": pointer(variables), "variableName": name}


def calls(*events):
    return {"m_PersistentCalls": {"m_Calls": list(events)}}


def event(identifier, method):
    return {
        "m_Target": pointer(identifier), "m_TargetAssemblyTypeName": "",
        "m_MethodName": method, "m_Mode": 1, "m_CallState": 2,
        "m_Arguments": {"m_ObjectArgument": pointer(), "m_ObjectArgumentAssemblyTypeName": "UnityEngine.Object, UnityEngine",
                        "m_IntArgument": 0, "m_FloatArgument": 0.0, "m_StringArgument": "", "m_BoolArgument": 0},
    }


def saved_double(name, number):
    prefix = bytes.fromhex("0001000000ffffffff010000000000000004010000000d53797374656d2e446f75626c6501000000076d5f76616c75650006")
    return {"name": name, "save": 1, "data": list(prefix + struct.pack("<d", number) + b"\x0b")}


class AndroidPack:
    def __init__(self, reference):
        payload = json.loads(reference.read_text(encoding="utf-8-sig"))["AndroidBuild"]
        environment = UnityPy.load(base64.b64decode(payload, validate=True))
        self.bundle = next(iter(environment.files.values()))
        self.serial = next(item for item in self.bundle.files.values() if hasattr(item, "objects"))
        self.templates = {}
        self.scripts = {}
        self.script_types = []
        self.ids = {}
        self.types = []
        self.type_indices = {}
        self.entries = {}
        self.records = {}
        self.assets = []
        self.textures = {}
        self.counter = 100000
        for obj in self.serial.objects.values():
            self.templates.setdefault(obj.type.name, obj)
            if obj.type.name == "MonoScript":
                self.scripts[obj.path_id] = obj.read_typetree()
        for obj in self.serial.objects.values():
            if obj.type.name == "MonoBehaviour":
                record = obj.read_typetree()
                name = self.scripts[record["m_Script"]["m_PathID"]]["m_ClassName"]
                self.templates.setdefault(name, obj)
            elif obj.type.name == "Shader":
                record = obj.read_typetree()
                self.templates[record["m_ParsedForm"]["m_Name"]] = obj
            elif obj.type.name == "Material":
                self.templates[obj.read_typetree()["m_Name"]] = obj

    def reserve(self):
        self.counter += 1
        return self.counter

    def add(self, kind, fields, *, script=None, identifier=None):
        template = self.templates[script or kind]
        obj = copy.copy(template)
        identifier = identifier or self.reserve()
        obj.path_id = identifier
        if script:
            script_id = self.script_id(script)
            fields = {"m_Enabled": 1, "m_Name": "", "m_GameObject": pointer(),
                      "m_Script": pointer(script_id), **fields}
        key = (kind, script)
        if key not in self.type_indices:
            serialized_type = copy.copy(template.serialized_type)
            serialized_type.type_dependencies = ()
            if script:
                ref = copy.copy(self.serial.script_types[0])
                ref.local_identifier_in_file = script_id
                serialized_type.script_type_index = len(self.script_types)
                self.script_types.append(ref)
            self.type_indices[key] = len(self.types)
            self.types.append(serialized_type)
        obj.type_id = self.type_indices[key]
        obj.serialized_type = self.types[obj.type_id]
        obj.save_typetree(fields)
        self.records[identifier] = fields
        self.entries[identifier] = obj
        return identifier

    def script_id(self, name):
        if name not in self.ids:
            template = self.templates[name].read_typetree()
            self.ids[name] = self.add("MonoScript", self.scripts[template["m_Script"]["m_PathID"]])
        return self.ids[name]

    def mono(self, name, owner=0, *, identifier=None, **fields):
        return self.add("MonoBehaviour", {"m_GameObject": pointer(owner), **fields},
                        script=name, identifier=identifier)

    def update(self, identifier, **fields):
        self.records[identifier].update(fields)
        self.entries[identifier].save_typetree(self.records[identifier])

    def texture(self, name, image):
        data = self.templates["Texture2D"].read_typetree()
        pixels = image.convert("RGBA").transpose(Image.Transpose.FLIP_TOP_BOTTOM).tobytes()
        data.update(m_Name=name, m_Width=image.width, m_Height=image.height,
                    m_CompleteImageSize=len(pixels), m_TextureFormat=4, m_MipCount=1,
                    m_IsReadable=True, m_StreamData={"offset": 0, "size": 0, "path": ""},
                    m_PlatformBlob=[], **{"image data": pixels})
        for coordinate in ("m_WrapU", "m_WrapV", "m_WrapW"):
            data["m_TextureSettings"][coordinate] = 1
        self.textures[name] = image.convert("RGBA").tobytes()
        return self.add("Texture2D", data)

    def game_object(self, name, *, parent=0, position=None, rotation=0):
        owner, transform = self.reserve(), self.reserve()
        self.add("GameObject", {"m_Component": [{"component": pointer(transform)}],
                               "m_Layer": 8, "m_Name": name, "m_Tag": 0, "m_IsActive": True},
                 identifier=owner)
        self.add("Transform", {
            "m_GameObject": pointer(owner), "m_LocalPosition": position or xyz(),
            "m_LocalRotation": {"x": 0, "y": 0, "z": math.sin(rotation / 2), "w": math.cos(rotation / 2)},
            "m_LocalScale": xyz(1, 1, 1), "m_Children": [], "m_Father": pointer(parent),
        }, identifier=transform)
        if parent:
            children = self.records[parent]["m_Children"] + [pointer(transform)]
            self.update(parent, m_Children=children)
        return owner, transform

    def attach(self, owner, *components):
        new = [{"component": pointer(component)} for component in components]
        self.update(owner, m_Component=self.records[owner]["m_Component"] + new)

    def closure(self, identifier):
        seen = set()
        pending = [identifier]
        while pending:
            item = pending.pop()
            if item in seen:
                continue
            seen.add(item)
            for ref in links(self.records[item]):
                if ref["m_FileID"]:
                    raise ValueError(f"External reference in {item}: {ref}")
                pending.append(ref["m_PathID"])
        return [pointer(item) for item in sorted(seen)]

    def android_payload(self, name):
        preload = []
        container = []
        for path, identifier in self.assets:
            references = self.closure(identifier)
            location = {"asset": pointer(identifier), "preloadIndex": len(preload),
                        "preloadSize": len(references)}
            container.append((f"assets/{name}/{path}", location))
            preload.extend(references)

        self.add("AssetBundle", {
            "m_Name": name, "m_PreloadTable": preload, "m_Container": container,
            "m_MainAsset": {"asset": pointer(), "preloadIndex": 0, "preloadSize": 0},
            "m_RuntimeCompatibility": 1, "m_AssetBundleName": name, "m_Dependencies": [],
            "m_IsStreamedSceneAssetBundle": False, "m_ExplicitDataLayout": 0,
            "m_PathFlags": 7, "m_SceneHashes": [],
        }, identifier=1)
        self.serial.objects = self.entries
        self.serial.types = self.types
        self.serial.script_types = self.script_types
        self.serial.ref_types = []
        self.serial.externals = []
        self.serial.userInformation = ""
        self.serial.name = "CAB-" + hashlib.md5(name.encode()).hexdigest()
        self.bundle.files = {self.serial.name: self.serial}
        return self.bundle.save(packer="lz4")



class SpritePack(AndroidPack):
    def __init__(self, template):
        super().__init__(template)
        self.template = template
        self.templates["Sprite"] = next(
            obj for obj in self.serial.objects.values()
            if obj.type.name == "Sprite" and obj.read_typetree()["m_RD"]["m_VertexData"]["m_VertexCount"] == 4
        )

    def sprite(self, image, name, pixels_per_unit, pivot=(.5, .5)):
        w, h = image.size
        tex = self.texture(name, image)
        for key in ("m_FilterMode", "m_Aniso"):
            self.records[tex]["m_TextureSettings"][key] = 1
        self.update(tex)
        view = self.templates["Sprite"].read_typetree()
        for link in links(view):
            link.update(pointer())
        left, right = -w*pivot[0]/pixels_per_unit, w*(1-pivot[0])/pixels_per_unit
        bottom, top = -h*pivot[1]/pixels_per_unit, h*(1-pivot[1])/pixels_per_unit
        key = dict(zip((f"data[{i}]" for i in range(4)), struct.unpack("<4I", hashlib.md5(name.encode()).digest())))
        rect = {"x": 0., "y": 0., "width": w, "height": h}
        view.update(m_Name=name, m_Rect=rect, m_PixelsToUnits=pixels_per_unit, m_Pivot=xy(*pivot),
                    m_Offset=xy((pivot[0]-.5)*w, (pivot[1]-.5)*h),
                    m_RenderDataKey=(key, 21300000), m_AtlasTags=[], m_PhysicsShape=[], m_Bones=[],
                    m_SpriteAtlas=pointer(), m_ScriptableObjects=[])
        data = view["m_RD"]
        data.update(texture=pointer(tex), alphaTexture=pointer(), secondaryTextures=[],
                    textureRect=rect, textureRectOffset=xy(), atlasRectOffset=xy(-1, -1),
                    uvTransform={"x": pixels_per_unit, "y": w*pivot[0], "z": pixels_per_unit, "w": h*pivot[1]},
                    m_Bindpose=[], m_IndexBuffer=list(struct.pack("<6H", 3, 0, 1, 2, 1, 0)),
                    m_SubMeshes=[{"firstByte": 0, "indexCount": 6, "topology": 0, "baseVertex": 0,
                                   "firstVertex": 0, "vertexCount": 4,
                                   "localAABB": {"m_Center": xyz((left+right)/2,(bottom+top)/2),
                                                 "m_Extent": xyz(w/(2*pixels_per_unit),h/(2*pixels_per_unit))}}])
        data["m_VertexData"].update(m_VertexCount=4, m_DataSize=struct.pack(
            "<20f", left,top,0, right,bottom,0, right,top,0, left,bottom,0, 0,1, 1,0, 1,1, 0,0
        ))
        return self.add("Sprite", view)

    def material(self):
        shader_fields = self.templates["SFS/Sprite With Depth"].read_typetree()
        for link in links(shader_fields):
            link.update(pointer())
        shader = self.add("Shader", shader_fields)
        art = self.templates["Shenzhou Sprite"].read_typetree()
        for link in links(art):
            link.update(pointer())
        art.update(m_Name="Solar Animation Sprite", m_Shader=pointer(shader))
        return self.add("Material", art)

    def draw_sprite(self, owner, image, name, pixels_per_unit, material, pivot=(.5, .5), sort=0):
        sprite = self.sprite(image, name, pixels_per_unit, pivot)
        width, height = image.size
        self.draw_sprite_reference(owner, sprite, xy(width / pixels_per_unit, height / pixels_per_unit), material, sort)

    def draw_sprite_reference(self, owner, sprite, size, material, sort=0):
        renderer = self.templates["SpriteRenderer"].read_typetree()
        for link in links(renderer):
            link.update(pointer())
        renderer.update(m_GameObject=pointer(owner), m_Sprite=pointer(sprite), m_Materials=[pointer(material)],
                        m_Color={"r": 1., "g": 1., "b": 1., "a": 1.}, m_SortingOrder=sort,
                        m_Size=size)
        self.attach(owner, self.add("SpriteRenderer", renderer))
