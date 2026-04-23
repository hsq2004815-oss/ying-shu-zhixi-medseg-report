import os
import argparse
import numpy as np
import medpy.metric.binary as mmb
from model.vmunet import VMUNetV2
from tqdm import tqdm
from PIL import Image
from model.unetdsbn import Unet2D
from utils.palette import color_map
from datasets.dataset import Dataset, ToTensor, CreateOnehotLabel, RandomCrop
import random
import torch
import torchvision.transforms as tfs
from torch.nn import DataParallel
from torch.nn import PairwiseDistance
from torch.utils.data import DataLoader
import logging
import csv
from datetime import datetime


parser = argparse.ArgumentParser()
parser.add_argument('--data_dir', type=str, default='/root/Dual-Normalization-modify/data/abdomen_ct2mr')
parser.add_argument('--n_classes', type=int, default=5, help='Number of classes including background')
parser.add_argument('--test_domain_list', nargs='+', default=['MR'], type=str)
parser.add_argument('--model_dir', type=str,  default='/root/Dual-Normalization-modify/ckpt/ab-mr2ct', help='Directory containing trained model')
parser.add_argument('--batch_size', type=int,  default=32)
parser.add_argument('--save_label', default=True, dest='save_label', action='store_true', help='Save prediction images')
parser.add_argument('--label_dir', type=str,  default='/root/Dual-Normalization-modify/result5/MMWHS', help='Directory to save prediction images')
parser.add_argument('--gpu_ids', type=str,  default='0', help='GPU to use')
parser.add_argument('--ignore_background', action='store_true', default=True, help='Ignore background class in metrics')
FLAGS = parser.parse_args()

def get_bn_statis(model, domain_id):
    means = []
    vars = []
    for name, param in model.state_dict().items():
        if 'bns.{}.running_mean'.format(domain_id) in name:
            means.append(param.clone())
        elif 'bns.{}.running_var'.format(domain_id) in name:
            vars.append(param.clone())
    return means, vars


def cal_distance(means_1, means_2, vars_1, vars_2):
    pdist = PairwiseDistance(p=2)
    dis = 0
    for (mean_1, mean_2, var_1, var_2) in zip(means_1, means_2, vars_1, vars_2):
        dis += (pdist(mean_1.reshape(1, mean_1.shape[0]), mean_2.reshape(1, mean_2.shape[0])) + pdist(var_1.reshape(1, var_1.shape[0]), var_2.reshape(1, var_2.shape[0])))
    return dis.item()

'''
Flair:371(model.eval())
T2:5446 (model.train())
T1:5446 (model.train())
5761
'''
# 设置随机种子
# seed = random.randrange(0, 10000, 7)
seed = 5446
random.seed(seed)
np.random.seed(seed)
torch.manual_seed(seed)
torch.cuda.manual_seed(seed)
torch.backends.cudnn.deterministic = True
torch.backends.cudnn.benchmark = False

#打印随机种子
print(f"Random seed is set to: {seed}")


if __name__ == '__main__':
    logging.basicConfig(level=logging.DEBUG, 
                    format='%(asctime)s - %(name)s - %(levelname)s - %(message)s',
                    handlers=[
                        logging.FileHandler("result.log"),
                        logging.StreamHandler()
                    ])
    os.environ['CUDA_VISIBLE_DEVICES'] = FLAGS.gpu_ids
    model_dir = FLAGS.model_dir
    n_classes = FLAGS.n_classes
    test_domain_list = FLAGS.test_domain_list
    num_domain = len(test_domain_list)
    print('Start Testing.')

    cmap = color_map(n_color=256, normalized=False).reshape(-1)
    
    
    if not os.path.exists(FLAGS.label_dir):
        os.mkdir(FLAGS.label_dir)
    
    for test_idx in range(num_domain):
        model = Unet2D(num_classes=n_classes, num_domains=2, norm='dsbn')
        # model.load_state_dict(torch.load(os.path.join(model_dir, 'final_model.pth')), strict=False)
        model.load_state_dict(torch.load(os.path.join(model_dir, 'final_model.pth')))
        model = DataParallel(model).cuda()
        means_list = []
        vars_list = []
        for i in range(2):
            means, vars = get_bn_statis(model, i)
            means_list.append(means)
            vars_list.append(vars)

        # model.eval()
        model.train()
        dataset = Dataset(base_dir=FLAGS.data_dir, split='test', domain_list=test_domain_list[test_idx],
                        transforms=tfs.Compose([
                            CreateOnehotLabel(num_classes=FLAGS.n_classes),
                            ToTensor()
                        ]))
        dataloader = DataLoader(dataset, batch_size=FLAGS.batch_size, shuffle=False, num_workers=8, pin_memory=True)
        tbar = tqdm(dataloader, ncols=150)
        total_dice = 0
        total_hd = 0
        total_asd = 0
        dice_list = []
        hd_list = []
        asd_list = []
        with torch.no_grad():
            for idx, (batch, id) in enumerate(tbar):
                sample_data = batch['image'].cuda()
                onehot_mask = batch['onehot_label'].detach().numpy()
                mask = batch['label'].detach().numpy()
                dis = 9999999999999999
                best_out = None
                for domain_id in range(2):
                    # model.load_state_dict(torch.load(os.path.join(model_dir, 'epoch_9.pth')))
                    output = model(sample_data, domain_label=domain_id*torch.ones(sample_data.shape[0], dtype=torch.long))
                    means, vars = get_bn_statis(model, domain_id)
                    new_dis = cal_distance(means, means_list[domain_id], vars, vars_list[domain_id])
                    if new_dis < dis:
                        best_out = output
                        dis = new_dis
                
                output = best_out
                pred_y = output.cpu().detach().numpy()
                pred_y = np.argmax(pred_y, axis=1)

                if pred_y.sum() == 0 or mask.sum() == 0:
                    total_dice += 0
                    total_hd += 100
                    total_asd += 100
                else:
                    total_dice += mmb.dc(pred_y, mask)
                    total_hd += mmb.hd95(pred_y, mask)
                    total_asd += mmb.asd(pred_y, mask)

                logging.info('Domain: {}, Dice: {}, HD: {}, ASD: {}'.format(
                    test_domain_list[test_idx],
                    round(100 * total_dice / (idx + 1), 2),
                    round(total_hd / (idx + 1), 2),
                    round(total_asd / (idx + 1), 2)
                ))


                # if FLAGS.save_label:
                #     if not os.path.exists(os.path.join(FLAGS.label_dir, test_domain_list[test_idx])):
                #         os.mkdir(os.path.join(FLAGS.label_dir, test_domain_list[test_idx]))
                #     for i, pred_mask in enumerate(pred_y):
                #         pred_mask = Image.fromarray(np.uint8(pred_mask.T))
                #         pred_mask = pred_mask.convert('P')
                #         pred_mask.putpalette(cmap)
                #         pred_mask.save(os.path.join(FLAGS.label_dir, test_domain_list[test_idx], id[i] + '.png'))
                if FLAGS.save_label:
                    # 创建目标文件夹路径
                    domain_dir = os.path.join(FLAGS.label_dir, test_domain_list[test_idx])
                    if not os.path.exists(domain_dir):
                        os.makedirs(domain_dir)

                    for i, pred_mask in enumerate(pred_y):
                        # 获取输入图像、预测图像和标签图像
                        # 确保输入图像是 RGB 格式并且转换为 [0, 255] 范围的 uint8 类型
                        input_img = batch['image'][i].cpu().detach().numpy()  # 获取图像数据
                        input_img = np.transpose(input_img, (1, 2, 0))  # 转换为 H, W, C 格式

                        # 检查是否是灰度图，如果是则转换为 RGB 图像
                        if input_img.shape[-1] == 1:  # 单通道（灰度图像）
                            input_img = np.repeat(input_img, 3, axis=-1)  # 将灰度图扩展为 RGB 图像
                        input_img = np.uint8(input_img * 255)  # 转换为 [0, 255] 范围的 uint8 类型

                        input_img = Image.fromarray(input_img)  # 创建输入图像
                        input_img = input_img.convert('RGB')  # 确保转换为 RGB 图像

                        # 预测图像
                        pred_mask_img = Image.fromarray(np.uint8(pred_mask.T))  # 转置使得预测图像维度正确
                        pred_mask_img = pred_mask_img.convert('P')  # 转换为调色板图像
                        pred_mask_img.putpalette(cmap)  # 使用调色板

                        # 标签图像
                        label_mask_img = Image.fromarray(np.uint8(mask[i].T))  # 标签图像
                        label_mask_img = label_mask_img.convert('P')  # 转换为调色板图像
                        label_mask_img.putpalette(cmap)  # 使用调色板

                        # 合并图像（左中右）
                        combined_img = Image.new('RGB', (input_img.width * 3, input_img.height))
                        combined_img.paste(input_img, (0, 0))  # 左边是输入图像
                        combined_img.paste(pred_mask_img.convert('RGB'), (input_img.width, 0))  # 中间是预测图像
                        combined_img.paste(label_mask_img.convert('RGB'), (input_img.width * 2, 0))  # 右边是标签图像

                        # 保存合并后的图像
                        label_filename = f"{id[i]}.png"  # 使用f-string构建文件名
                        combined_img.save(os.path.join(domain_dir, label_filename))