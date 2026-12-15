// SPDX-License-Identifier: GPL-2.0-only
/*
 * Keep the MSM8909 audio subsystem's bus clocks running.
 *
 * On the MiTAC N564 audio runs on the QDSP6 in the modem firmware, which
 * reaches LPASS over AHB. Unlike on MSM8916, the DSP does not turn on the
 * ULTAUDIO AHB fabric / PCNOC clocks itself: with them off its first LPASS
 * access ends in "ABT_dal.c: AHB Bus hang is detected" and a modem crash.
 * The stock Android kernel kept them on for the DSP; this driver does the
 * same for every clock listed in its DT node.
 */
#include <linux/clk.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>

struct lpass_clks {
	struct clk_bulk_data *clks;
	int num;
};

static int n564_lpass_clocks_probe(struct platform_device *pdev)
{
	struct lpass_clks *lc;
	int ret, i;

	lc = devm_kzalloc(&pdev->dev, sizeof(*lc), GFP_KERNEL);
	if (!lc)
		return -ENOMEM;

	lc->num = devm_clk_bulk_get_all(&pdev->dev, &lc->clks);
	if (lc->num < 0)
		return dev_err_probe(&pdev->dev, lc->num, "cannot get clocks\n");

	ret = clk_bulk_prepare_enable(lc->num, lc->clks);
	if (ret)
		return dev_err_probe(&pdev->dev, ret, "cannot enable clocks\n");

	for (i = 0; i < lc->num; i++)
		dev_info(&pdev->dev, "%s on (%lu Hz)\n", lc->clks[i].id,
			 clk_get_rate(lc->clks[i].clk));

	platform_set_drvdata(pdev, lc);
	return 0;
}

static void n564_lpass_clocks_remove(struct platform_device *pdev)
{
	struct lpass_clks *lc = platform_get_drvdata(pdev);

	clk_bulk_disable_unprepare(lc->num, lc->clks);
}

static const struct of_device_id n564_lpass_clocks_of_match[] = {
	{ .compatible = "mitac,n564-lpass-clocks" },
	{ }
};
MODULE_DEVICE_TABLE(of, n564_lpass_clocks_of_match);

static struct platform_driver n564_lpass_clocks_driver = {
	.probe = n564_lpass_clocks_probe,
	.remove = n564_lpass_clocks_remove,
	.driver = {
		.name = "n564-lpass-clocks",
		.of_match_table = n564_lpass_clocks_of_match,
	},
};
module_platform_driver(n564_lpass_clocks_driver);

MODULE_DESCRIPTION("Keep MSM8909 LPASS bus clocks on for the modem DSP (MiTAC N564)");
MODULE_LICENSE("GPL");
