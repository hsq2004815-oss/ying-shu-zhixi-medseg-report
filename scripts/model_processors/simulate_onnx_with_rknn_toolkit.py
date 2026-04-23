import argparse
from pathlib import Path

import numpy as np
from rknn.api import RKNN


def parse_args():
    parser = argparse.ArgumentParser(description="Build ONNX and run RKNN Toolkit2 simulator.")
    parser.add_argument("--onnx", required=True)
    parser.add_argument("--target", default="rk3588")
    parser.add_argument("--size", type=int, default=240)
    return parser.parse_args()


def main():
    args = parse_args()
    onnx_path = Path(args.onnx).resolve()
    if not onnx_path.exists():
        raise FileNotFoundError(onnx_path)

    input_data = np.random.default_rng(42).random((1, 1, args.size, args.size), dtype=np.float32)
    rknn = RKNN(verbose=True)
    try:
        ret = rknn.config(target_platform=args.target)
        print("config ret =", ret)
        if ret != 0:
            raise RuntimeError(f"config failed: {ret}")

        ret = rknn.load_onnx(model=str(onnx_path))
        print("load_onnx ret =", ret)
        if ret != 0:
            raise RuntimeError(f"load_onnx failed: {ret}")

        ret = rknn.build(do_quantization=False)
        print("build ret =", ret)
        if ret != 0:
            raise RuntimeError(f"build failed: {ret}")

        ret = rknn.init_runtime()
        print("init_runtime ret =", ret)
        if ret != 0:
            raise RuntimeError(f"init_runtime failed: {ret}")

        outputs = rknn.inference(inputs=[input_data], data_format="nchw")
        print("outputs =", [(np.asarray(item).shape, np.asarray(item).dtype, float(np.min(item)), float(np.max(item))) for item in outputs])
    finally:
        rknn.release()


if __name__ == "__main__":
    main()
