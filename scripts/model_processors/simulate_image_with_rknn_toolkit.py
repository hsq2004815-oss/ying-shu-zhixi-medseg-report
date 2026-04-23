import argparse
from pathlib import Path

import numpy as np
from PIL import Image
from rknn.api import RKNN


def parse_args():
    parser = argparse.ArgumentParser(description="Run ONNX->RKNN simulator on one image and save mask/overlay.")
    parser.add_argument("--onnx", required=True)
    parser.add_argument("--image", required=True)
    parser.add_argument("--mask-output", required=True)
    parser.add_argument("--overlay-output", required=True)
    parser.add_argument("--target", default="rk3588")
    parser.add_argument("--size", type=int, default=240)
    return parser.parse_args()


def load_image(path, size):
    image = Image.open(path).convert("L")
    original_size = image.size
    resized = image.resize((size, size), Image.BILINEAR)
    array = np.asarray(resized).astype(np.float32)
    if array.max() > array.min():
        array = (array - array.min()) / (array.max() - array.min())
    elif array.max() > 1:
        array = array / 255.0
    return image, array.reshape(1, 1, size, size), original_size


def save_outputs(original_gray, mask_240, mask_output, overlay_output):
    mask_image = Image.fromarray((mask_240 * 255).astype(np.uint8), mode="L")
    mask_image = mask_image.resize(original_gray.size, Image.NEAREST)
    mask_output.parent.mkdir(parents=True, exist_ok=True)
    overlay_output.parent.mkdir(parents=True, exist_ok=True)
    mask_image.save(mask_output)

    original_rgba = original_gray.convert("RGBA")
    mask_array = np.asarray(mask_image) > 0
    overlay = np.zeros((mask_array.shape[0], mask_array.shape[1], 4), dtype=np.uint8)
    overlay[..., 0] = 255
    overlay[..., 1] = 60
    overlay[..., 2] = 60
    overlay[..., 3] = np.where(mask_array, 150, 0).astype(np.uint8)
    overlay_image = Image.alpha_composite(original_rgba, Image.fromarray(overlay, mode="RGBA"))
    overlay_image.save(overlay_output)


def main():
    args = parse_args()
    onnx_path = Path(args.onnx).resolve()
    image_path = Path(args.image).resolve()
    mask_output = Path(args.mask_output).resolve()
    overlay_output = Path(args.overlay_output).resolve()

    original_gray, input_data, _ = load_image(image_path, args.size)
    rknn = RKNN(verbose=False)
    try:
        ret = rknn.config(target_platform=args.target)
        if ret != 0:
            raise RuntimeError(f"config failed: {ret}")
        ret = rknn.load_onnx(model=str(onnx_path))
        if ret != 0:
            raise RuntimeError(f"load_onnx failed: {ret}")
        ret = rknn.build(do_quantization=False)
        if ret != 0:
            raise RuntimeError(f"build failed: {ret}")
        ret = rknn.init_runtime()
        if ret != 0:
            raise RuntimeError(f"init_runtime failed: {ret}")
        outputs = rknn.inference(inputs=[input_data], data_format="nchw")
        logits = np.asarray(outputs[0])
        if logits.ndim != 4:
            raise RuntimeError(f"Unexpected output shape: {logits.shape}")
        if logits.shape[1] == 1:
            mask = (logits[0, 0] > 0.5).astype(np.uint8)
        else:
            mask = (np.argmax(logits, axis=1)[0] > 0).astype(np.uint8)
        save_outputs(original_gray, mask, mask_output, overlay_output)
        print(f"mask={mask_output}")
        print(f"overlay={overlay_output}")
        print(f"output_shape={logits.shape}, min={float(logits.min())}, max={float(logits.max())}")
    finally:
        rknn.release()


if __name__ == "__main__":
    main()
