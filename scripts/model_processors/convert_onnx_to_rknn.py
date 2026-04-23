import argparse
import json
from pathlib import Path

from rknn.api import RKNN


def parse_args():
    parser = argparse.ArgumentParser(description="Convert ONNX model to RKNN for RK3588.")
    parser.add_argument("--onnx", required=True, help="Input ONNX model path")
    parser.add_argument("--output", required=True, help="Output RKNN model path")
    parser.add_argument("--target", default="rk3588", help="RKNN target platform")
    parser.add_argument("--quantize", action="store_true", help="Enable quantization")
    parser.add_argument("--dataset", default="", help="Dataset file for quantization")
    return parser.parse_args()


def main():
    args = parse_args()
    onnx_path = Path(args.onnx).resolve()
    output_path = Path(args.output).resolve()
    output_path.parent.mkdir(parents=True, exist_ok=True)

    if not onnx_path.exists():
        raise FileNotFoundError(f"ONNX model not found: {onnx_path}")
    if args.quantize and not args.dataset:
        raise ValueError("--dataset is required when --quantize is enabled")

    rknn = RKNN(verbose=True)
    report = {
        "onnx": str(onnx_path),
        "output": str(output_path),
        "target": args.target,
        "quantize": bool(args.quantize),
    }
    try:
        ret = rknn.config(target_platform=args.target)
        if ret != 0:
            raise RuntimeError(f"rknn.config failed: {ret}")

        ret = rknn.load_onnx(model=str(onnx_path))
        if ret != 0:
            raise RuntimeError(f"rknn.load_onnx failed: {ret}")

        ret = rknn.build(do_quantization=bool(args.quantize), dataset=args.dataset if args.dataset else None)
        if ret != 0:
            raise RuntimeError(f"rknn.build failed: {ret}")

        ret = rknn.export_rknn(str(output_path))
        if ret != 0:
            raise RuntimeError(f"rknn.export_rknn failed: {ret}")

        report["status"] = "success"
        report["size"] = output_path.stat().st_size
        print(json.dumps(report, ensure_ascii=False, indent=2))
    finally:
        rknn.release()


if __name__ == "__main__":
    main()
