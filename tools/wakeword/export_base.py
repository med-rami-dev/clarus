#!/usr/bin/env python3
"""Write openWakeWord's shared front end (melspectrogram + Google speech
embedding, Apache 2.0) into one small binary that Clarus's C++ detector reads:
  python export_base.py melspectrogram.onnx embedding_model.onnx oww_base.bin
Format (little endian): b"CWB1", then the STFT real (257x512) and imag
(257x512) kernels and the mel matrix (257x32) as float32, then int32 nconv
and for each conv: outC inC kh kw padW act pool, weights, bias(outC).
pool: 0 none, 1 = 2x2/2, 2 = 1x2/(1,2).
"""
import sys, struct
import numpy as np, onnx
from onnx import numpy_helper

mel, emb, out = sys.argv[1:4]
m = onnx.load(mel); I = {i.name: numpy_helper.to_array(i) for i in m.graph.initializer}
convs = [n for n in m.graph.node if n.op_type == "Conv"]
real = I[convs[0].input[1]].reshape(257, 512); imag = I[convs[1].input[1]].reshape(257, 512)
melW = [I[n.input[1]] for n in m.graph.node if n.op_type == "MatMul"][0]
assert melW.shape == (257, 32)

e = onnx.load(emb); E = {i.name: numpy_helper.to_array(i) for i in e.graph.initializer}
nodes = list(e.graph.node)
layers = []
for i, n in enumerate(nodes):
    if n.op_type != "Conv": continue
    W = E[n.input[1]]; b = E[n.input[2]] if len(n.input) > 2 else np.zeros(W.shape[0], np.float32)
    pads = [a.ints for a in n.attribute if a.name == "pads"]
    padW = 1 if pads and list(pads[0]) == [0, 1, 0, 1] else 0
    act = 1 if i + 1 < len(nodes) and nodes[i + 1].op_type == "LeakyRelu" else 0
    pool = 0
    for k in nodes[i + 1:i + 4]:
        if k.op_type == "Conv": break
        if k.op_type == "MaxPool":
            ks = [a.ints for a in k.attribute if a.name == "kernel_shape"][0]
            pool = 1 if list(ks) == [2, 2] else 2
    layers.append((W.astype(np.float32), b.astype(np.float32), padW, act, pool))
assert len(layers) == 20
with open(out, "wb") as f:
    f.write(b"CWB1")
    for a in (real, imag, melW): f.write(np.ascontiguousarray(a, np.float32).tobytes())
    f.write(struct.pack("<i", len(layers)))
    for W, b, padW, act, pool in layers:
        oc, ic, kh, kw = W.shape
        f.write(struct.pack("<7i", oc, ic, kh, kw, padW, act, pool))
        f.write(W.tobytes()); f.write(b.tobytes())
print("wrote", out)
