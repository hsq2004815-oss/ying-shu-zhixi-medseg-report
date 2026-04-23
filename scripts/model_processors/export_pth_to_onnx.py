import argparse
import json
import sys
from pathlib import Path

import numpy as np
import torch
from torch import nn


def parse_args():
    parser = argparse.ArgumentParser(description="Export project PTH model to ONNX.")
    parser.add_argument("--model-root", default="runtime/pytorch_models")
    parser.add_argument("--weight", required=True, help="Relative path under model-root, e.g. t1ce/t2.pth")
    parser.add_argument("--output", required=True)
    parser.add_argument("--input-size", type=int, default=240)
    parser.add_argument("--opset", type=int, default=11)
    parser.add_argument("--mode", choices=["plain", "enhanced"], default="plain")
    parser.add_argument("--domain-id", type=int, default=0)
    return parser.parse_args()


def load_state_dict(path):
    try:
        state = torch.load(path, map_location="cpu", weights_only=True)
    except TypeError:
        state = torch.load(path, map_location="cpu")
    if isinstance(state, dict) and "state_dict" in state and isinstance(state["state_dict"], dict):
        state = state["state_dict"]
    if not isinstance(state, dict):
        raise RuntimeError("Unsupported checkpoint format")
    return state


def infer_class_count(state):
    weight = state.get("seg1.weight")
    if weight is None:
        weight = state.get("module.seg1.weight")
    if weight is None:
        raise RuntimeError("Cannot infer num_classes: seg1.weight missing")
    return int(weight.shape[0])


def build_model(model_root, state, mode):
    sys.path.insert(0, str(model_root))
    if mode == "enhanced":
        from model.unetdsbn0 import Unet2D
    else:
        from model.unetdsbn import Unet2D

    num_classes = infer_class_count(state)
    model = Unet2D(num_classes=num_classes, num_domains=2, norm="dsbn")
    if mode == "enhanced":
        model.load_state_dict(state)
        load_mode = "strict"
    else:
        missing, unexpected = model.load_state_dict(state, strict=False)
        load_mode = f"partial missing={len(missing)} unexpected={len(unexpected)}"
    model.eval()
    return model, num_classes, load_mode


class FixedDomainBatchNorm2d(nn.Module):
    def __init__(self, source, domain_id):
        super().__init__()
        if not hasattr(source, "bns"):
            raise TypeError("Expected DSBN module with bns")
        domain_id = max(0, min(int(domain_id), len(source.bns) - 1))
        self.bn = source.bns[domain_id]

    def forward(self, x, domain_label=None):
        if domain_label is None:
            return self.bn(x)
        return self.bn(x), domain_label


def freeze_domain_specific_batch_norm(module, domain_id):
    for name, child in list(module.named_children()):
        if hasattr(child, "bns") and isinstance(getattr(child, "bns"), nn.ModuleList):
            setattr(module, name, FixedDomainBatchNorm2d(child, domain_id))
        else:
            freeze_domain_specific_batch_norm(child, domain_id)


class ExportWrapper(torch.nn.Module):
    def __init__(self, model):
        super().__init__()
        self.model = model

    def forward(self, x):
        domain_label = torch.zeros(1, dtype=torch.long, device=x.device)
        return self.model(x, domain_label=domain_label)


def main():
    args = parse_args()
    model_root = Path(args.model_root).resolve()
    weight_path = model_root / args.weight
    output_path = Path(args.output).resolve()
    output_path.parent.mkdir(parents=True, exist_ok=True)

    state = load_state_dict(weight_path)
    model, num_classes, load_mode = build_model(model_root, state, args.mode)
    freeze_domain_specific_batch_norm(model, args.domain_id)
    wrapper = ExportWrapper(model)
    wrapper.eval()
    dummy = torch.randn(1, 1, args.input_size, args.input_size)

    with torch.no_grad():
        pt_output = wrapper(dummy).detach().cpu().numpy()

    torch.onnx.export(
        wrapper,
        dummy,
        str(output_path),
        input_names=["input"],
        output_names=["output"],
        opset_version=args.opset,
        dynamic_axes=None,
        dynamo=False,
        do_constant_folding=True,
    )

    report = {
        "weight": args.weight,
        "mode": args.mode,
        "num_classes": num_classes,
        "load_mode": load_mode,
        "domain_id": args.domain_id,
        "input_shape": [1, 1, args.input_size, args.input_size],
        "output_shape": list(pt_output.shape),
        "output_min": float(np.min(pt_output)),
        "output_max": float(np.max(pt_output)),
        "onnx": str(output_path),
    }
    print(json.dumps(report, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
